#include "decod_logger.h"
#include "uds_client.h"
#include "link_uart.h"
#include "isotp.h"
#include "twai_handler.h"
#include "csv_out.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "DECOD";

// ECU de destino do DID (ver decod_logger.h para a heuristica usada)
typedef enum {
    DECOD_TARGET_DME = 0,
    DECOD_TARGET_ABS,
    DECOD_TARGET_KOMBI,
} decod_target_t;

typedef struct {
    uint16_t       did;
    decod_target_t target;
    uint8_t        enabled;        // 0/1 - EDITE AQUI para ligar/desligar o sinal (recompile+reflash)
    const char    *tabela;
    const char    *sinal_original;
    const char    *sinal_pt;
    uint8_t        byte_offset;    // offset em bytes dentro do payload da resposta do DID (pos SID+DID)
    uint8_t        tamanho;        // tamanho do campo em bytes
    uint16_t       bitmask;        // 0 = sem mascara (usa o campo inteiro)
    bool           is_signed;
    bool           is_text;        // string/bytes crus (VIN, serial, etc.) - sem escala numerica
    double         factor1;
    double         factor2;        // nunca 0 (garantido pelo gerador da tabela)
    double         offset_val;
} decod_signal_t;

// ============================================================================
//  TABELA DE SINAIS - gerada a partir de g310_sinais_equacoes.csv (pasta mae
//  do projeto), um sinal por linha, na mesma ordem/agrupamento por DID do CSV.
//  NAO editar os valores de decodificacao aqui alem do campo "enabled" (3o
//  campo de cada linha) sem re-conferir contra o CSV de origem - risco de
//  erro de transcricao.
//
//  Formula aplicada: valor = bruto_mascarado * factor1 / factor2 + offset_val
//  (bruto_mascarado = (bruto & bitmask) >> shift do bit menos significativo
//  setado na mascara; se bitmask == 0, usa o campo bruto inteiro)
//
//  ATENCAO - ECU de destino (coluna 2, DECOD_TARGET_*): o CSV de origem NAO
//  informa qual ECU responde cada DID. Heuristica usada (ver decod_logger.h):
//    tabela original comeca com "ABS_"  -> ABS   (0x29)
//    tabela original contem "KOMBI"     -> KOMBI (0x60)
//    qualquer outro caso                -> DME   (0x12), unico endereco ja
//                                           confirmado neste projeto (did_probe.c)
//  A maior parte dos DIDs fora de 0x60xx/0x62xx/0x64xx/0xF1xx (isto e, a
//  maioria dos 0xE0xx/0xE1xx) esta com enabled=0 por padrao justamente
//  porque o alvo DME e um palpite ate ser confirmado por sniffing real no
//  veiculo - habilite com cautela e confira a resposta.
//
//  ANOMALIA CONHECIDA NO CSV DE ORIGEM: o DID 0xF18C (ECU_ID_SN) aparece com
//  DUAS definicoes conflitantes (tamanho=10 bytes e tamanho=3 bytes). Ambas
//  foram mantidas abaixo, ambas desabilitadas por padrao - confira contra
//  g310_sinais_equacoes.csv antes de habilitar qualquer uma das duas.
//
//  Sinais ja habilitados (enabled=1) por padrao: os 4 DIDs que did_probe.c
//  ja confirma respondendo no DME (0x6400, 0x6403, 0x6404, 0x6412) - servem
//  de exemplo funcional logo no primeiro flash.
// ============================================================================
static const decod_signal_t g_decod_table[] = {
    { 0x4001, DECOD_TARGET_DME, 0, "STATUS_ECU_MR", "STAT_ECU_STATUS", "Ecu status", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 2 csv: valor = bruto (sem escala)
    { 0x4008, DECOD_TARGET_DME, 0, "_SLZ_BOLZEN_POSITION", "STAT_POSITION", "Posicao", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 3 csv: digital / bitfield (ON/OFF)
    { 0x6200, DECOD_TARGET_DME, 0, "TEMPERATUR_MR", "STAT_TEMPERATUR_ANSAUGLUFT_WERT", "Temperatura ar de admissao", 0, 2, 0x0000, true, false, 0.05, 1.0, 0.0 }, // linha 4 csv: valor = bruto * 0.05 / 1.0
    { 0x6200, DECOD_TARGET_DME, 0, "TEMPERATUR_MR", "STAT_TEMPERATUR_MOTOR_WERT", "Temperatura motor", 4, 2, 0x0000, true, false, 0.05, 1.0, 0.0 }, // linha 5 csv: valor = bruto * 0.05 / 1.0
    { 0x6200, DECOD_TARGET_DME, 0, "TEMPERATUR_MR", "STAT_TEMPERATUR_OEL_WERT", "Temperatura oleo", 8, 2, 0x0000, true, false, 0.05, 1.0, 0.0 }, // linha 6 csv: valor = bruto * 0.05 / 1.0
    { 0x6202, DECOD_TARGET_DME, 0, "DRUCK_MR", "STAT_DRUCK_UMGEBUNG_WERT", "Pressao umgebung", 0, 2, 0x0000, false, false, 10.0, 256.0, 0.0 }, // linha 7 csv: valor = bruto * 10.0 / 256.0
    { 0x6202, DECOD_TARGET_DME, 0, "DRUCK_MR", "STAT_DRUCK_KRAFTSTOFF_WERT", "Pressao combustivel", 4, 2, 0x0000, true, false, 1.0, 5.0, 0.0 }, // linha 8 csv: valor = bruto * 1.0 / 5.0
    { 0x6203, DECOD_TARGET_DME, 0, "DREHZAHL_MR", "STAT_DREHZAHL_MOTOR_WERT", "Rotacao motor", 0, 2, 0x0000, false, false, 1.0, 4.0, 0.0 }, // linha 9 csv: valor = bruto * 1.0 / 4.0
    { 0x6203, DECOD_TARGET_DME, 0, "DREHZAHL_MR", "STAT_DREHZAHL_LEERLAUF_SOLL_WERT", "Rotacao marcha lenta soll", 2, 2, 0x0000, false, false, 1.0, 4.0, 0.0 }, // linha 10 csv: valor = bruto * 1.0 / 4.0
    { 0x6204, DECOD_TARGET_DME, 1, "SPANNUNG_MR", "STAT_SPANNUNG_BATTERIE_WERT", "Tensao bateria", 0, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 11 csv: valor = bruto * 1.0 / 1000.0
    { 0x620A, DECOD_TARGET_DME, 0, "LAMBDAREGELUNG_MR", "STAT_LAMBDAREGELUNG_BANK1_FAKTOR_WERT", "Controle lambda banco 1 faktor", 0, 2, 0x0000, false, false, 2.0, 65536.0, 0.0 }, // linha 12 csv: valor = bruto * 2.0 / 65536.0
    { 0x620A, DECOD_TARGET_DME, 0, "LAMBDAREGELUNG_MR", "STAT_LAMBDAREGELUNG_BANK2_FAKTOR_WERT", "Controle lambda banco 2 faktor", 2, 2, 0x0000, false, false, 2.0, 65536.0, 0.0 }, // linha 13 csv: valor = bruto * 2.0 / 65536.0
    { 0x620A, DECOD_TARGET_DME, 0, "LAMBDAREGELUNG_MR", "STAT_LAMBDAREGELUNG_BANK1", "Controle lambda banco 1", 4, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 14 csv: valor = bruto (sem escala)
    { 0x620A, DECOD_TARGET_DME, 0, "LAMBDAREGELUNG_MR", "STAT_LAMBDAREGELUNG_BANK2", "Controle lambda banco 2", 5, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 15 csv: valor = bruto (sem escala)
    { 0x620C, DECOD_TARGET_DME, 0, "ZUENDUNG_MR", "STAT_ZUENDUNG_WINKEL_IST_WERT", "Ignicao angulo ist", 0, 1, 0x0000, true, false, 191.25, 255.0, 0.0 }, // linha 16 csv: valor = bruto * 191.25 / 255.0
    { 0x620C, DECOD_TARGET_DME, 0, "ZUENDUNG_MR", "STAT_ZUENDUNG_SCHLIESSZEIT_ZUENDSPULEN_WERT", "Ignicao tempo de carga bobinas", 1, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 17 csv: valor = bruto * 1.0 / 1000.0
    { 0x620D, DECOD_TARGET_DME, 1, "EINSPRITZUNG_MR", "STAT_EINSPRITZUNG_DAUER_BANK1_WERT", "Injecao duracao banco 1", 0, 2, 0x0000, false, false, 8.0, 1000.0, 0.0 }, // linha 18 csv: valor = bruto * 8.0 / 1000.0
    { 0x620D, DECOD_TARGET_DME, 0, "EINSPRITZUNG_MR", "STAT_EINSPRITZUNG_DAUER_BANK2_WERT", "Injecao duracao banco 2", 2, 2, 0x0000, false, false, 8.0, 1000.0, 0.0 }, // linha 19 csv: valor = bruto * 8.0 / 1000.0
    { 0x620E, DECOD_TARGET_DME, 0, "ASC_MR", "STAT_ASC_TASTER", "Asc botao", 7, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 20 csv: valor = bruto (sem escala)
    { 0x620E, DECOD_TARGET_DME, 0, "ASC_MR", "STAT_ASC_RADIUSKORREKTUR_WERT", "Asc correcao de raio", 8, 2, 0x0000, true, false, 4000.0, 65536.0, 0.0 }, // linha 21 csv: valor = bruto * 4000.0 / 65536.0
    { 0x6210, DECOD_TARGET_DME, 0, "DROSSELKLAPPE_MR", "STAT_DROSSELKLAPPE1_KANAL1_WERT", "Corpo de borboleta 1 canal", 0, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 22 csv: valor = bruto * 1.0 / 100.0
    { 0x6210, DECOD_TARGET_DME, 0, "DROSSELKLAPPE_MR", "STAT_DROSSELKLAPPE1_KANAL2_WERT", "Corpo de borboleta 1 canal 2", 4, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 23 csv: valor = bruto * 1.0 / 100.0
    { 0x6210, DECOD_TARGET_DME, 0, "DROSSELKLAPPE_MR", "STAT_DROSSELKLAPPE2_KANAL1_WERT", "Corpo de borboleta 2 canal 1", 8, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 24 csv: valor = bruto * 1.0 / 100.0
    { 0x6210, DECOD_TARGET_DME, 0, "DROSSELKLAPPE_MR", "STAT_DROSSELKLAPPE2_KANAL2_WERT", "Corpo de borboleta 2 canal", 12, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 25 csv: valor = bruto * 1.0 / 100.0
    { 0x6211, DECOD_TARGET_DME, 0, "FAHRWERTGEBER_MR", "STAT_FAHRWERTGEBER_ISTWERT_WERT", "Punho do acelerador valor atual", 8, 2, 0x0000, true, false, 1600.0, 65536.0, 0.0 }, // linha 26 csv: valor = bruto * 1600.0 / 65536.0
    { 0x6212, DECOD_TARGET_DME, 0, "SENSORBOX_MR", "STAT_SENSORBOX_SCHRAEGLAGE_WERT", "Sensor inercial angulo de inclinacao", 8, 2, 0x0000, true, false, 0.0439, 1.0, 0.0 }, // linha 27 csv: valor = bruto * 0.0439 / 1.0
    { 0x6213, DECOD_TARGET_DME, 0, "GETRIEBE_MR", "STAT_GETRIEBE_ISTGANG", "Cambio marcha engatada", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 28 csv: valor = bruto (sem escala)
    { 0x6214, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_SEITENSTUETZENSTAENDER", "Interruptor cavalete lateral", 2, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 29 csv: valor = bruto (sem escala)
    { 0x6214, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_KUPPLUNG", "Interruptor embreagem", 3, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 30 csv: valor = bruto (sem escala)
    { 0x6214, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_OELNIVEAU", "Interruptor nivel de oleo", 4, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 31 csv: valor = bruto (sem escala)
    { 0x6214, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_START", "Interruptor start", 5, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 32 csv: valor = bruto (sem escala)
    { 0x6214, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_NOTAUS", "Interruptor parada de emergencia", 7, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 33 csv: valor = bruto (sem escala)
    { 0x6214, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_BREMSLICHT_VORN", "Interruptor luz de freio dianteiro", 8, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 34 csv: valor = bruto (sem escala)
    { 0x6214, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_BREMSLICHT_HINTEN", "Interruptor luz de freio traseiro", 9, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 35 csv: valor = bruto (sem escala)
    { 0x6214, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_FAHRZEUGMODUS", "Interruptor modo do veiculo", 10, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 36 csv: valor = bruto (sem escala)
    { 0x6215, DECOD_TARGET_DME, 0, "ANLASSER_MR", "STAT_ANLASSER_ANSTEUERUNG", "Motor de partida acionamento", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 37 csv: valor = bruto (sem escala)
    { 0x6215, DECOD_TARGET_DME, 0, "ANLASSER_MR", "STAT_ANLASSER_FREIGABE", "Motor de partida liberacao", 2, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 38 csv: valor = bruto (sem escala)
    { 0x6216, DECOD_TARGET_DME, 0, "LAMBDASONDENHEIZUNG_MR", "STAT_SONDENHEIZUNG_ANSTEUERUNG_BANK1", "Aquecimento da sonda acionamento banco 1", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 39 csv: digital / bitfield (ON/OFF)
    { 0x6216, DECOD_TARGET_DME, 0, "LAMBDASONDENHEIZUNG_MR", "STAT_SONDENHEIZUNG_ANSTEUERUNG_BANK2", "Aquecimento da sonda acionamento banco 2", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 40 csv: digital / bitfield (ON/OFF)
    { 0x6217, DECOD_TARGET_DME, 0, "KRAFTSTOFFPUMPE_MR", "STAT_KRAFTSTOFFPUMPE_TESTERKONTROLLE", "Bomba de combustivel controle pelo tester", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 41 csv: valor = bruto (sem escala)
    { 0x6218, DECOD_TARGET_DME, 0, "ELUEFTER_MR", "STAT_ELUEFTER_ANSTEUERUNG", "Eletroventilador acionamento", 2, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 42 csv: valor = bruto (sem escala)
    { 0x6220, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_NEUTRAL_WERT", "Adaptacao cambio neutral", 0, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 43 csv: valor = bruto * 1.0 / 1000.0
    { 0x6220, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_GANG1_WERT", "Adaptacao cambio gang1", 2, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 44 csv: valor = bruto * 1.0 / 1000.0
    { 0x6220, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_GANG2_WERT", "Adaptacao cambio gang2", 4, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 45 csv: valor = bruto * 1.0 / 1000.0
    { 0x6220, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_GANG3_WERT", "Adaptacao cambio gang3", 6, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 46 csv: valor = bruto * 1.0 / 1000.0
    { 0x6220, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_GANG4_WERT", "Adaptacao cambio gang4", 8, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 47 csv: valor = bruto * 1.0 / 1000.0
    { 0x6220, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_GANG5_WERT", "Adaptacao cambio gang5", 10, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 48 csv: valor = bruto * 1.0 / 1000.0
    { 0x6220, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_GANG6_WERT", "Adaptacao cambio gang6", 12, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 49 csv: valor = bruto * 1.0 / 1000.0
    { 0x6220, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE", "Adaptacao cambio", 14, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 50 csv: digital / bitfield (ON/OFF)
    { 0x6221, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE1_KANAL1_OBEN_WERT", "Adaptacao corpo de borboleta 1 canal superior", 0, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 51 csv: valor = bruto * 1.0 / 100.0
    { 0x6221, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE1_KANAL1_UNTEN_WERT", "Adaptacao corpo de borboleta 1 canal inferior", 2, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 52 csv: valor = bruto * 1.0 / 100.0
    { 0x6221, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE1_KANAL2_OBEN_WERT", "Adaptacao corpo de borboleta 1 canal 2 superior", 4, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 53 csv: valor = bruto * 1.0 / 100.0
    { 0x6221, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE1_KANAL2_UNTEN_WERT", "Adaptacao corpo de borboleta 1 canal 2 inferior", 6, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 54 csv: valor = bruto * 1.0 / 100.0
    { 0x6221, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE1", "Adaptacao corpo de borboleta 1", 8, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 55 csv: valor = bruto (sem escala)
    { 0x6221, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE2_KANAL1_OBEN_WERT", "Adaptacao corpo de borboleta 2 canal 1 superior", 11, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 56 csv: valor = bruto * 1.0 / 100.0
    { 0x6221, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE2_KANAL1_UNTEN_WERT", "Adaptacao corpo de borboleta 2 canal 1 inferior", 13, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 57 csv: valor = bruto * 1.0 / 100.0
    { 0x6221, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE2_KANAL2_OBEN_WERT", "Adaptacao corpo de borboleta 2 canal superior", 15, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 58 csv: valor = bruto * 1.0 / 100.0
    { 0x6221, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE2_KANAL2_UNTEN_WERT", "Adaptacao corpo de borboleta 2 canal inferior", 17, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 59 csv: valor = bruto * 1.0 / 100.0
    { 0x6221, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE2", "Adaptacao corpo de borboleta 2", 19, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 60 csv: valor = bruto (sem escala)
    { 0x6222, DECOD_TARGET_DME, 0, "ADAPTION_FAHRWERTGEBER_LESEN_MR", "STAT_ADAPTION_FAHRWERTGEBER_KANAL1_OBEN_WERT", "Adaptacao punho do acelerador canal 1 superior", 0, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 61 csv: valor = bruto * 1.0 / 100.0
    { 0x6222, DECOD_TARGET_DME, 0, "ADAPTION_FAHRWERTGEBER_LESEN_MR", "STAT_ADAPTION_FAHRWERTGEBER_KANAL1_UNTEN_WERT", "Adaptacao punho do acelerador canal 1 inferior", 2, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 62 csv: valor = bruto * 1.0 / 100.0
    { 0x6222, DECOD_TARGET_DME, 0, "ADAPTION_FAHRWERTGEBER_LESEN_MR", "STAT_ADAPTION_FAHRWERTGEBER_KANAL2_OBEN_WERT", "Adaptacao punho do acelerador canal 2 superior", 4, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 63 csv: valor = bruto * 1.0 / 100.0
    { 0x6222, DECOD_TARGET_DME, 0, "ADAPTION_FAHRWERTGEBER_LESEN_MR", "STAT_ADAPTION_FAHRWERTGEBER_KANAL2_UNTEN_WERT", "Adaptacao punho do acelerador canal 2 inferior", 6, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 64 csv: valor = bruto * 1.0 / 100.0
    { 0x6222, DECOD_TARGET_DME, 0, "ADAPTION_FAHRWERTGEBER_LESEN_MR", "STAT_ADAPTION_FAHRWERTGEBER", "Adaptacao punho do acelerador", 8, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 65 csv: valor = bruto (sem escala)
    { 0x6400, DECOD_TARGET_DME, 0, "TEMPERATUR_MR", "STAT_TEMPERATUR_ANSAUGLUFT_WERT", "Temperatura ar de admissao", 0, 2, 0x0000, true, false, 0.05, 1.0, 0.0 }, // linha 66 csv: valor = bruto * 0.05 / 1.0
    { 0x6400, DECOD_TARGET_DME, 0, "TEMPERATUR_MR", "STAT_TEMPERATUR_MOTOR_WERT", "Temperatura motor", 4, 2, 0x0000, true, false, 0.05, 1.0, 0.0 }, // linha 67 csv: valor = bruto * 0.05 / 1.0
    { 0x6400, DECOD_TARGET_DME, 0, "TEMPERATUR_MR", "STAT_TEMPERATUR_OEL_WERT", "Temperatura oleo", 8, 2, 0x0000, true, false, 0.05, 1.0, 0.0 }, // linha 68 csv: valor = bruto * 0.05 / 1.0
    { 0x6402, DECOD_TARGET_DME, 0, "DRUCK_MR", "STAT_DRUCK_UMGEBUNG_WERT", "Pressao umgebung", 0, 2, 0x0000, false, false, 10.0, 256.0, 0.0 }, // linha 69 csv: valor = bruto * 10.0 / 256.0
    { 0x6402, DECOD_TARGET_DME, 0, "DRUCK_MR", "STAT_DRUCK_KRAFTSTOFF_WERT", "Pressao combustivel", 4, 2, 0x0000, false, false, 1.0, 5.0, 0.0 }, // linha 70 csv: valor = bruto * 1.0 / 5.0
    { 0x6403, DECOD_TARGET_DME, 0, "DREHZAHL_MR", "STAT_DREHZAHL_MOTOR_WERT", "Rotacao motor", 0, 2, 0x0000, false, false, 1.0, 4.0, 0.0 }, // linha 71 csv: valor = bruto * 1.0 / 4.0
    { 0x6403, DECOD_TARGET_DME, 0, "DREHZAHL_MR", "STAT_DREHZAHL_LEERLAUF_SOLL_WERT", "Rotacao marcha lenta soll", 2, 2, 0x0000, false, false, 1.0, 4.0, 0.0 }, // linha 72 csv: valor = bruto * 1.0 / 4.0
    { 0x6403, DECOD_TARGET_DME, 0, "DREHZAHL_MR", "STAT_DREHZAHL_NOCKENWELLE_WERT", "Rotacao arvore de comando", 12, 2, 0x0000, true, false, 1.0, 4.0, 0.0 }, // linha 73 csv: valor = bruto * 1.0 / 4.0
    { 0x6404, DECOD_TARGET_DME, 0, "SPANNUNG_MR", "STAT_SPANNUNG_BATTERIE_WERT", "Tensao bateria", 0, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 74 csv: valor = bruto * 1.0 / 1000.0
    { 0x6404, DECOD_TARGET_DME, 0, "SPANNUNG_MR", "STAT_SPANNUNG_ADC_BTS_UEKP_WERT", "Tensao adc bts uekp", 8, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 75 csv: valor = bruto * 1.0 / 1000.0
    { 0x6404, DECOD_TARGET_DME, 0, "SPANNUNG_MR", "STAT_SPANNUNG_ADC_OELSTANDSGEBER_WERT", "Tensao adc sensor de nivel oleo", 30, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 76 csv: valor = bruto * 1.0 / 1000.0
    { 0x6404, DECOD_TARGET_DME, 0, "SPANNUNG_MR", "STAT_SPANNUNG_ADC_VERSORGUNG_STARTERRELAIS_WERT", "Tensao adc alimentacao rele de partida", 32, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 77 csv: valor = bruto * 1.0 / 1000.0
    { 0x6410, DECOD_TARGET_DME, 0, "DROSSELKLAPPE_MR", "STAT_DROSSELKLAPPE1_KANAL1_WERT", "Corpo de borboleta 1 canal", 0, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 78 csv: valor = bruto * 1.0 / 100.0
    { 0x6410, DECOD_TARGET_DME, 0, "DROSSELKLAPPE_MR", "STAT_DROSSELKLAPPE1_KANAL2_WERT", "Corpo de borboleta 1 canal 2", 4, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 79 csv: valor = bruto * 1.0 / 100.0
    { 0x6410, DECOD_TARGET_DME, 0, "DROSSELKLAPPE_MR", "STAT_DROSSELKLAPPE2_KANAL1_WERT", "Corpo de borboleta 2 canal 1", 8, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 80 csv: valor = bruto * 1.0 / 100.0
    { 0x6410, DECOD_TARGET_DME, 0, "DROSSELKLAPPE_MR", "STAT_DROSSELKLAPPE2_KANAL2_WERT", "Corpo de borboleta 2 canal", 12, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 81 csv: valor = bruto * 1.0 / 100.0
    { 0x6411, DECOD_TARGET_DME, 0, "FAHRWERTGEBER_MR", "STAT_FAHRWERTGEBER_ISTWERT_WERT", "Punho do acelerador valor atual", 8, 2, 0x0000, true, false, 1600.0, 65536.0, 0.0 }, // linha 82 csv: valor = bruto * 1600.0 / 65536.0
    { 0x6412, DECOD_TARGET_DME, 0, "SENSORBOX_MR", "STAT_SENSORBOX_SCHRAEGLAGE_WERT", "Sensor inercial angulo de inclinacao", 8, 2, 0x0000, true, false, 0.0439, 1.0, 0.0 }, // linha 83 csv: valor = bruto * 0.0439 / 1.0
    { 0x6413, DECOD_TARGET_DME, 0, "GETRIEBE_MR", "STAT_GETRIEBE_ISTGANG", "Cambio marcha engatada", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 84 csv: valor = bruto (sem escala)
    { 0x6414, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_SEITENSTUETZENSTAENDER", "Interruptor cavalete lateral", 2, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 85 csv: valor = bruto (sem escala)
    { 0x6414, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_KUPPLUNG", "Interruptor embreagem", 3, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 86 csv: valor = bruto (sem escala)
    { 0x6414, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_OELNIVEAU", "Interruptor nivel de oleo", 4, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 87 csv: valor = bruto (sem escala)
    { 0x6414, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_START", "Interruptor start", 5, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 88 csv: valor = bruto (sem escala)
    { 0x6414, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_NOTAUS", "Interruptor parada de emergencia", 7, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 89 csv: valor = bruto (sem escala)
    { 0x6414, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_BREMSLICHT_VORN", "Interruptor luz de freio dianteiro", 8, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 90 csv: valor = bruto (sem escala)
    { 0x6414, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_BREMSLICHT_HINTEN", "Interruptor luz de freio traseiro", 9, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 91 csv: valor = bruto (sem escala)
    { 0x6414, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_FAHRZEUGMODUS", "Interruptor modo do veiculo", 10, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 92 csv: valor = bruto (sem escala)
    { 0x6414, DECOD_TARGET_DME, 0, "SCHALTER_MR", "STAT_SCHALTER_KUPPLUNG_2", "Interruptor embreagem 2", 12, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 93 csv: valor = bruto (sem escala)
    { 0x6415, DECOD_TARGET_DME, 0, "ANLASSER_MR", "STAT_ANLASSER_ANSTEUERUNG", "Motor de partida acionamento", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 94 csv: valor = bruto (sem escala)
    { 0x6415, DECOD_TARGET_DME, 0, "ANLASSER_MR", "STAT_ANLASSER_FREIGABE", "Motor de partida liberacao", 2, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 95 csv: valor = bruto (sem escala)
    { 0x6416, DECOD_TARGET_DME, 0, "LAMBDASONDENHEIZUNG_MR", "STAT_SONDENHEIZUNG_ANSTEUERUNG_BANK1", "Aquecimento da sonda acionamento banco 1", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 96 csv: digital / bitfield (ON/OFF)
    { 0x6416, DECOD_TARGET_DME, 0, "LAMBDASONDENHEIZUNG_MR", "STAT_SONDENHEIZUNG_ANSTEUERUNG_BANK2", "Aquecimento da sonda acionamento banco 2", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 97 csv: digital / bitfield (ON/OFF)
    { 0x6417, DECOD_TARGET_DME, 0, "KRAFTSTOFFPUMPE_MR", "STAT_KRAFTSTOFFPUMPE_BTS_EKP_FREIGABE", "Bomba de combustivel bts ekp liberacao", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 98 csv: valor = bruto (sem escala)
    { 0x6417, DECOD_TARGET_DME, 0, "KRAFTSTOFFPUMPE_MR", "STAT_KRAFTSTOFFPUMPE_TESTERKONTROLLE", "Bomba de combustivel controle pelo tester", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 99 csv: valor = bruto (sem escala)
    { 0x6418, DECOD_TARGET_DME, 0, "ELUEFTER_MR", "STAT_ELUEFTER_ANSTEUERUNG", "Eletroventilador acionamento", 2, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 100 csv: valor = bruto (sem escala)
    { 0x641D, DECOD_TARGET_DME, 0, "ABGASKLAPPENSTELLER_MR", "STAT_ABGASKLAPPENSTELLER_POSITION_WERT", "Atuador da valvula de escape posicao", 0, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 101 csv: valor = bruto * 1.0 / 100.0
    { 0x641D, DECOD_TARGET_DME, 0, "ABGASKLAPPENSTELLER_MR", "STAT_ABGASKLAPPENSTELLER_ABGLEICH", "Atuador da valvula de escape calibracao", 3, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 102 csv: digital / bitfield (ON/OFF)
    { 0x6428, DECOD_TARGET_DME, 0, "BREITBANDLAMBDASONDE_MR", "STAT_BREITBANDLAMBDASONDE_IST_LAMBDA_BANK1_WERT", "Breitbandlambdasonde ist lambda banco 1", 0, 2, 0x0000, false, false, 16.0, 65536.0, 0.0 }, // linha 103 csv: valor = bruto * 16.0 / 65536.0
    { 0x6428, DECOD_TARGET_DME, 0, "BREITBANDLAMBDASONDE_MR", "STAT_BREITBANDLAMBDASONDE_IST_LAMBDA_BANK2_WERT", "Breitbandlambdasonde ist lambda banco 2", 6, 2, 0x0000, false, false, 16.0, 65536.0, 0.0 }, // linha 104 csv: valor = bruto * 16.0 / 65536.0
    { 0x6430, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_NEUTRAL_WERT", "Adaptacao cambio neutral", 0, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 105 csv: valor = bruto * 1.0 / 1000.0
    { 0x6430, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_GANG1_WERT", "Adaptacao cambio gang1", 2, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 106 csv: valor = bruto * 1.0 / 1000.0
    { 0x6430, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_GANG2_WERT", "Adaptacao cambio gang2", 4, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 107 csv: valor = bruto * 1.0 / 1000.0
    { 0x6430, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_GANG3_WERT", "Adaptacao cambio gang3", 6, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 108 csv: valor = bruto * 1.0 / 1000.0
    { 0x6430, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_GANG4_WERT", "Adaptacao cambio gang4", 8, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 109 csv: valor = bruto * 1.0 / 1000.0
    { 0x6430, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_GANG5_WERT", "Adaptacao cambio gang5", 10, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 110 csv: valor = bruto * 1.0 / 1000.0
    { 0x6430, DECOD_TARGET_DME, 0, "ADAPTION_GETRIEBE_LESEN_MR", "STAT_ADAPTION_GETRIEBE_GANG6_WERT", "Adaptacao cambio gang6", 12, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 111 csv: valor = bruto * 1.0 / 1000.0
    { 0x6431, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE1_KANAL1_OBEN_WERT", "Adaptacao corpo de borboleta 1 canal superior", 0, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 112 csv: valor = bruto * 1.0 / 100.0
    { 0x6431, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE1_KANAL1_UNTEN_WERT", "Adaptacao corpo de borboleta 1 canal inferior", 2, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 113 csv: valor = bruto * 1.0 / 100.0
    { 0x6431, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE1_KANAL2_OBEN_WERT", "Adaptacao corpo de borboleta 1 canal 2 superior", 4, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 114 csv: valor = bruto * 1.0 / 100.0
    { 0x6431, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE1_KANAL2_UNTEN_WERT", "Adaptacao corpo de borboleta 1 canal 2 inferior", 6, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 115 csv: valor = bruto * 1.0 / 100.0
    { 0x6431, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE1", "Adaptacao corpo de borboleta 1", 8, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 116 csv: valor = bruto (sem escala)
    { 0x6431, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE2_KANAL1_OBEN_WERT", "Adaptacao corpo de borboleta 2 canal 1 superior", 11, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 117 csv: valor = bruto * 1.0 / 100.0
    { 0x6431, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE2_KANAL1_UNTEN_WERT", "Adaptacao corpo de borboleta 2 canal 1 inferior", 13, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 118 csv: valor = bruto * 1.0 / 100.0
    { 0x6431, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE2_KANAL2_OBEN_WERT", "Adaptacao corpo de borboleta 2 canal superior", 15, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 119 csv: valor = bruto * 1.0 / 100.0
    { 0x6431, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE2_KANAL2_UNTEN_WERT", "Adaptacao corpo de borboleta 2 canal inferior", 17, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 120 csv: valor = bruto * 1.0 / 100.0
    { 0x6431, DECOD_TARGET_DME, 0, "ADAPTION_DROSSELKLAPPE_LESEN_MR", "STAT_ADAPTION_DROSSELKLAPPE2", "Adaptacao corpo de borboleta 2", 19, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 121 csv: valor = bruto (sem escala)
    { 0x6432, DECOD_TARGET_DME, 0, "ADAPTION_FAHRWERTGEBER_LESEN_MR", "STAT_ADAPTION_FAHRWERTGEBER_KANAL1_OBEN_WERT", "Adaptacao punho do acelerador canal 1 superior", 0, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 122 csv: valor = bruto * 1.0 / 100.0
    { 0x6432, DECOD_TARGET_DME, 0, "ADAPTION_FAHRWERTGEBER_LESEN_MR", "STAT_ADAPTION_FAHRWERTGEBER_KANAL1_UNTEN_WERT", "Adaptacao punho do acelerador canal 1 inferior", 2, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 123 csv: valor = bruto * 1.0 / 100.0
    { 0x6432, DECOD_TARGET_DME, 0, "ADAPTION_FAHRWERTGEBER_LESEN_MR", "STAT_ADAPTION_FAHRWERTGEBER_KANAL2_OBEN_WERT", "Adaptacao punho do acelerador canal 2 superior", 4, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 124 csv: valor = bruto * 1.0 / 100.0
    { 0x6432, DECOD_TARGET_DME, 0, "ADAPTION_FAHRWERTGEBER_LESEN_MR", "STAT_ADAPTION_FAHRWERTGEBER_KANAL2_UNTEN_WERT", "Adaptacao punho do acelerador canal 2 inferior", 6, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 125 csv: valor = bruto * 1.0 / 100.0
    { 0x6432, DECOD_TARGET_DME, 0, "ADAPTION_FAHRWERTGEBER_LESEN_MR", "STAT_ADAPTION_FAHRWERTGEBER", "Adaptacao punho do acelerador", 8, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 126 csv: valor = bruto (sem escala)
    { 0x6434, DECOD_TARGET_DME, 0, "ADAPTION_SCHRAEGLAGE_LESEN_MR", "STAT_ADAPTION_SCHRAEGLAGE_GIERRATE_WERT", "Adaptacao angulo de inclinacao taxa guinada", 0, 2, 0x0000, true, false, 1.0, 2000.0, 0.0 }, // linha 127 csv: valor = bruto * 1.0 / 2000.0
    { 0x6434, DECOD_TARGET_DME, 0, "ADAPTION_SCHRAEGLAGE_LESEN_MR", "STAT_ADAPTION_SCHRAEGLAGE_ROLLRATE_WERT", "Adaptacao angulo de inclinacao taxa rolagem", 2, 2, 0x0000, true, false, 1.0, 2000.0, 0.0 }, // linha 128 csv: valor = bruto * 1.0 / 2000.0
    { 0x6435, DECOD_TARGET_DME, 0, "ADAPTION_LEERLAUF_LESEN_MR", "STAT_ADAPTION_LEERLAUF_VORSTEUERUNG_WERT", "Adaptacao marcha lenta vorsteuerung", 0, 2, 0x0000, true, false, 100.0, 32768.0, 0.0 }, // linha 129 csv: valor = bruto * 100.0 / 32768.0
    { 0x6436, DECOD_TARGET_DME, 0, "ADAPTION_SCHALTHEBEL_LESEN_MR", "STAT_ADAPTION_SCHALTHEBEL_SENSOR_WERT", "Adaptacao alavanca de cambio sensor", 0, 2, 0x0000, true, false, 100.0, 32768.0, 0.0 }, // linha 130 csv: valor = bruto * 100.0 / 32768.0
    { 0x6490, DECOD_TARGET_DME, 0, "LAMBDAREGELUNG_MR", "STAT_LAMBDAREGELUNG_BANK1_FAKTOR_WERT", "Controle lambda banco 1 faktor", 0, 2, 0x0000, false, false, 2.0, 65536.0, 0.0 }, // linha 131 csv: valor = bruto * 2.0 / 65536.0
    { 0x6490, DECOD_TARGET_DME, 0, "LAMBDAREGELUNG_MR", "STAT_LAMBDAREGELUNG_BANK2_FAKTOR_WERT", "Controle lambda banco 2 faktor", 2, 2, 0x0000, false, false, 2.0, 65536.0, 0.0 }, // linha 132 csv: valor = bruto * 2.0 / 65536.0
    { 0x6490, DECOD_TARGET_DME, 0, "LAMBDAREGELUNG_MR", "STAT_LAMBDAREGELUNG_BANK1", "Controle lambda banco 1", 4, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 133 csv: valor = bruto (sem escala)
    { 0x6490, DECOD_TARGET_DME, 0, "LAMBDAREGELUNG_MR", "STAT_LAMBDAREGELUNG_BANK2", "Controle lambda banco 2", 5, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 134 csv: valor = bruto (sem escala)
    { 0x6491, DECOD_TARGET_DME, 0, "LAST_MR", "STAT_LAST_LEERLAUF", "Carga marcha lenta", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 135 csv: valor = bruto (sem escala)
    { 0x6491, DECOD_TARGET_DME, 0, "LAST_MR", "STAT_LAST_VOLLLAST", "Carga plena", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 136 csv: valor = bruto (sem escala)
    { 0x6492, DECOD_TARGET_DME, 0, "ZUENDUNG_MR", "STAT_ZUENDUNG_WINKEL_IST_WERT", "Ignicao angulo ist", 0, 1, 0x0000, true, false, 191.25, 255.0, 0.0 }, // linha 137 csv: valor = bruto * 191.25 / 255.0
    { 0x6492, DECOD_TARGET_DME, 0, "ZUENDUNG_MR", "STAT_ZUENDUNG_SCHLIESSZEIT_ZUENDSPULEN_WERT", "Ignicao tempo de carga bobinas", 1, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 138 csv: valor = bruto * 1.0 / 1000.0
    { 0x6493, DECOD_TARGET_DME, 0, "EINSPRITZUNG_MR", "STAT_EINSPRITZUNG_DAUER_BANK1_WERT", "Injecao duracao banco 1", 0, 2, 0x0000, false, false, 8.0, 1000.0, 0.0 }, // linha 139 csv: valor = bruto * 8.0 / 1000.0
    { 0x6493, DECOD_TARGET_DME, 0, "EINSPRITZUNG_MR", "STAT_EINSPRITZUNG_DAUER_BANK2_WERT", "Injecao duracao banco 2", 2, 2, 0x0000, false, false, 8.0, 1000.0, 0.0 }, // linha 140 csv: valor = bruto * 8.0 / 1000.0
    { 0x6494, DECOD_TARGET_DME, 0, "ASC_MR", "STAT_ASC_TASTER", "Asc botao", 7, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 141 csv: valor = bruto (sem escala)
    { 0x6494, DECOD_TARGET_DME, 0, "ASC_MR", "STAT_ASC_RADIUSKORREKTUR_WERT", "Asc correcao de raio", 8, 2, 0x0000, true, false, 4000.0, 65536.0, 0.0 }, // linha 142 csv: valor = bruto * 4000.0 / 65536.0
    { 0x64D1, DECOD_TARGET_DME, 0, "IDR_ADAPTION_FAHRWERTGEBER_MR", "STAT_IDR_ADAPTION_FAHRWERTGEBER_KANAL1_OBEN_WERT", "Idr adaptacao punho do acelerador canal 1 superior", 0, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 143 csv: valor = bruto * 1.0 / 100.0
    { 0x64D1, DECOD_TARGET_DME, 0, "IDR_ADAPTION_FAHRWERTGEBER_MR", "STAT_IDR_ADAPTION_FAHRWERTGEBER_KANAL1_UNTEN_WERT", "Idr adaptacao punho do acelerador canal 1 inferior", 2, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 144 csv: valor = bruto * 1.0 / 100.0
    { 0x64D1, DECOD_TARGET_DME, 0, "IDR_ADAPTION_FAHRWERTGEBER_MR", "STAT_IDR_ADAPTION_FAHRWERTGEBER_KANAL2_OBEN_WERT", "Idr adaptacao punho do acelerador canal 2 superior", 4, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 145 csv: valor = bruto * 1.0 / 100.0
    { 0x64D1, DECOD_TARGET_DME, 0, "IDR_ADAPTION_FAHRWERTGEBER_MR", "STAT_IDR_ADAPTION_FAHRWERTGEBER_KANAL2_UNTEN_WERT", "Idr adaptacao punho do acelerador canal 2 inferior", 6, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 146 csv: valor = bruto * 1.0 / 100.0
    { 0x64D1, DECOD_TARGET_DME, 0, "IDR_ADAPTION_FAHRWERTGEBER_MR", "STAT_IDR_ADAPTION_FAHRWERTGEBER", "Idr adaptacao punho do acelerador", 8, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 147 csv: digital / bitfield (ON/OFF)
    { 0x64D2, DECOD_TARGET_DME, 0, "IDR_ADAPTION_SCHALTHEBEL_MR", "STAT_IDR_ADAPTION_SCHALTHEBEL_SENSOR_WERT", "Idr adaptacao alavanca de cambio sensor", 0, 2, 0x0000, true, false, 100.0, 32768.0, 0.0 }, // linha 148 csv: valor = bruto * 100.0 / 32768.0
    { 0x6601, DECOD_TARGET_DME, 0, "MM_DIGITAL_KILL_MR", "STAT_DIGITAL_KILL", "Digital kill", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 149 csv: digital / bitfield (ON/OFF)
    { 0x6602, DECOD_TARGET_DME, 0, "MM_DIGITAL_START_MR", "STAT_DIGITAL_START", "Digital start", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 150 csv: digital / bitfield (ON/OFF)
    { 0x6603, DECOD_TARGET_DME, 0, "MM_DIGITAL_SEITENSTUETZE_MR", "STAT_DIGITAL_SEITENSTUETZE", "Digital seitenstuetze", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 151 csv: digital / bitfield (ON/OFF)
    { 0x6606, DECOD_TARGET_DME, 0, "MM_DIGITAL_START_RELAIS_MR", "STAT_START_RELAIS", "Start relais", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 152 csv: digital / bitfield (ON/OFF)
    { 0x6607, DECOD_TARGET_DME, 0, "MM_DIGITAL_EL_KRAFTSTOFF_PUMPE_RELAIS_MR", "STAT_DIGITAL_EL_KRAFTSTOFF_PUMPE_RELAIS", "Digital el combustivel pumpe relais", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 153 csv: digital / bitfield (ON/OFF)
    { 0x6608, DECOD_TARGET_DME, 0, "MM_DIGITAL_LUEFTER_RELAIS_MR", "STAT_DIGITAL_LUEFTER_RELAIS", "Digital ventilador relais", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 154 csv: digital / bitfield (ON/OFF)
    { 0x660A, DECOD_TARGET_DME, 0, "MM_DIGITAL_START_FREIGABE_MR", "STAT_DIGITAL_START_FREIGABE", "Digital start liberacao", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 155 csv: digital / bitfield (ON/OFF)
    { 0x6621, DECOD_TARGET_DME, 0, "MM_BATTERIESPANNUNG_MR", "STAT_BATTERIESPANNUNG_WERT", "Tensao da bateria", 0, 2, 0x0000, false, false, 1.0, 10.0, 0.0 }, // linha 156 csv: valor = bruto * 1.0 / 10.0
    { 0x6624, DECOD_TARGET_DME, 0, "MM_KUPPLUNGSSCHALTER_ROHWERT_MR", "STAT_KUPPLUNGSSCHALTER_ROHWERT_WERT", "Embreagem sschalter valor bruto", 0, 2, 0x0000, false, false, 488.0, 100.0, 0.0 }, // linha 157 csv: valor = bruto * 488.0 / 100.0
    { 0x6625, DECOD_TARGET_DME, 0, "MM_KUPPLUNGSSCHALTER_MR", "STAT_KUPPLUNGSSCHALTER", "Embreagem sschalter", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 158 csv: digital / bitfield (ON/OFF)
    { 0x6627, DECOD_TARGET_DME, 0, "MM_OELNIVEAU_MR", "STAT_OELNIVEAU", "Nivel de oleo", 0, 2, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 159 csv: digital / bitfield (ON/OFF)
    { 0x662B, DECOD_TARGET_DME, 0, "MM_KUEHLWASSER_TEMP_MR", "STAT_KUEHLWASSER_TEMP_WERT", "Kuehlwasser temperatura", 0, 2, 0x0000, false, false, 1.0, 1.0, -40.0 }, // linha 160 csv: valor = bruto * 1.0 / 1.0 + -40.0
    { 0x662D, DECOD_TARGET_DME, 0, "MM_ANSAUGLUFT_TEMP_MR", "STAT_ANSAUGLUFT_TEMP_WERT", "Ar de admissao temperatura", 0, 2, 0x0000, false, false, 1.0, 1.0, -40.0 }, // linha 161 csv: valor = bruto * 1.0 / 1.0 + -40.0
    { 0x662E, DECOD_TARGET_DME, 0, "MM_LAMBDA_ROHWERT_MR", "STAT_LAMBDA_ROHWERT_WERT", "Lambda valor bruto", 0, 2, 0x0000, false, false, 488.0, 100.0, 0.0 }, // linha 162 csv: valor = bruto * 488.0 / 100.0
    { 0x6642, DECOD_TARGET_DME, 0, "MM_DROSSELKLAPPE_WINKEL_MR", "STAT_DROSSELKLAPPE_WINKEL_WERT", "Corpo de borboleta angulo", 0, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 163 csv: valor = bruto * 1.0 / 100.0
    { 0x6643, DECOD_TARGET_DME, 0, "MM_DROSSELKLAPPE_POSITION_MR", "STAT_DROSSELKLAPPE_POSITION_WERT", "Corpo de borboleta posicao", 0, 2, 0x0000, false, false, 100.0, 256.0, 0.0 }, // linha 164 csv: valor = bruto * 100.0 / 256.0
    { 0x6646, DECOD_TARGET_DME, 0, "MM_GANG_MR", "STAT_GANG", "Gang", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 165 csv: digital / bitfield (ON/OFF)
    { 0x6648, DECOD_TARGET_DME, 0, "MM_DIGITAL_LAMBDA_HEIZUNG_MR", "STAT_DIGITAL_LAMBDA_HEIZUNG", "Digital lambda heizung", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 166 csv: digital / bitfield (ON/OFF)
    { 0x664B, DECOD_TARGET_DME, 0, "MM_DIGITAL_LAMBDA_REGELUNG_MR", "STAT_DIGITAL_LAMBDA_REGELUNG", "Digital lambda regelung", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 167 csv: digital / bitfield (ON/OFF)
    { 0x6652, DECOD_TARGET_DME, 0, "MM_ZYLINDER1_EINSPRITZDAUER_MR", "STAT_ZYLINDER1_EINSPRITZDAUER_WERT", "Cilindro 1 duracao de injecao", 0, 4, 0x0000, false, false, 1.0, 500.0, 0.0 }, // linha 168 csv: valor = bruto * 1.0 / 500.0
    { 0x6680, DECOD_TARGET_DME, 0, "MM_MOTORDREHZAHL_MR", "STAT_MOTORDREHZAHL_WERT", "Motorrotacao", 0, 2, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 169 csv: valor = bruto (sem escala)
    { 0x6681, DECOD_TARGET_DME, 0, "MM_FAHRZEUG_GESCHWINDIGKEIT_MR", "STAT_FAHRZEUG_GESCHWINDIGKEIT_WERT", "Veiculo velocidade", 0, 2, 0x0000, false, false, 1.0, 4.0, 0.0 }, // linha 170 csv: valor = bruto * 1.0 / 4.0
    { 0x6685, DECOD_TARGET_DME, 0, "MM_STEPPERMOTOR_MR", "STAT_STEPPERMOTOR_WERT", "Steppermotor", 0, 2, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 171 csv: valor = bruto (sem escala)
    { 0x6688, DECOD_TARGET_DME, 0, "MM_LEERLAUF_DREHZAHL_SOLL_MR", "STAT_LEERLAUF_DREHZAHL_SOLL_WERT", "Marcha lenta rotacao soll", 0, 2, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 172 csv: valor = bruto (sem escala)
    { 0xD122, DECOD_TARGET_DME, 0, "GWSZ_ANZEIGE_WERT", "STAT_GWSZ_ANZEIGE_WERT", "Gwsz anzeige", 0, 4, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 173 csv: valor = bruto (sem escala)
    { 0xDC54, DECOD_TARGET_DME, 0, "HO_INFO", "STAT_HAENDLER_NUMMER_TEXT", "Haendler nummer text", 0, 5, 0x0000, false, true, 1.0, 1.0, 0.0 }, // linha 174 csv: texto/bytes crus (sem escala numerica)
    { 0xDC54, DECOD_TARGET_DME, 0, "HO_INFO", "STAT_ERSTZULASSUNGSDATUM_TAG_WERT", "Erstzulassungsdatum tag", 5, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 175 csv: valor = bruto (sem escala)
    { 0xDC54, DECOD_TARGET_DME, 0, "HO_INFO", "STAT_ERSTZULASSUNGSDATUM_MONAT_WERT", "Erstzulassungsdatum monat", 6, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 176 csv: valor = bruto (sem escala)
    { 0xDC54, DECOD_TARGET_DME, 0, "HO_INFO", "STAT_ERSTZULASSUNGSDATUM_JAHR_WERT", "Erstzulassungsdatum jahr", 7, 2, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 177 csv: valor = bruto (sem escala)
    { 0xE00E, DECOD_TARGET_DME, 0, "EWS_KL15_MR", "STAT_KL15_DIG", "Kl15 dig", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 178 csv: digital / bitfield (ON/OFF)
    { 0xE010, DECOD_TARGET_DME, 0, "HUPE_MR", "STAT_HUPE_EIN", "Buzina", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 179 csv: valor = bruto (sem escala)
    { 0xE011, DECOD_TARGET_DME, 0, "BREMSLICHT_MR", "STAT_BREMSLICHT_WERT", "Luz de freio", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 180 csv: valor = bruto (sem escala)
    { 0xE013, DECOD_TARGET_DME, 0, "KL_15_HW_DIGITAL_MR", "STAT_KL_15_HW_DIGITAL_EIN", "Kl 15 hw digital", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 181 csv: valor = bruto (sem escala)
    { 0xE02B, DECOD_TARGET_DME, 0, "VARIANTENCODIERUNG", "STAT_VARIANTE", "Variante e", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 182 csv: digital / bitfield (ON/OFF)
    { 0xE02C, DECOD_TARGET_DME, 0, "BATTERIESPANNUNG", "STAT_BATTERIESPANNUNG_WERT", "Tensao da bateria", 0, 1, 0x0000, false, false, 0.08, 1.0, 0.0 }, // linha 183 csv: valor = bruto * 0.08 / 1.0
    { 0xE02D, DECOD_TARGET_DME, 0, "DIGITAL_IN_BOSCH", "STAT_ANZEIGE_WL", "Anzeige wl", 0, 1, 0x0038, false, false, 1.0, 1.0, 0.0 }, // linha 184 csv: digital / bitfield (mascara 0x38)
    { 0xE02E, DECOD_TARGET_DME, 0, "RADGESCHWINDIGKEIT_VORNE", "STAT_V_RAD_VORNE_WERT", "V roda dianteiro", 0, 2, 0x0000, false, false, 0.0625, 1.0, 0.0 }, // linha 185 csv: valor = bruto * 0.0625 / 1.0
    { 0xE02F, DECOD_TARGET_DME, 0, "RADGESCHWINDIGKEIT_HINTEN", "STAT_V_RAD_HINTEN_WERT", "V roda traseiro", 0, 2, 0x0000, false, false, 0.0625, 1.0, 0.0 }, // linha 186 csv: valor = bruto * 0.0625 / 1.0
    { 0xE030, DECOD_TARGET_DME, 0, "DRUCKSENSOR_BOSCH", "STAT_DRUCKSENSOR_WERT", "Sensor de pressao", 0, 2, 0x0000, true, false, 1.0, 32.0, 0.0 }, // linha 187 csv: valor = bruto * 1.0 / 32.0
    { 0xE034, DECOD_TARGET_DME, 0, "BREMSLICHTSCHALTER_BOSCH", "STAT_BLS_H", "Bls h", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 188 csv: digital / bitfield (ON/OFF)
    { 0xE034, DECOD_TARGET_DME, 0, "BREMSLICHTSCHALTER_BOSCH", "STAT_BLS_V", "Bls v", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 189 csv: digital / bitfield (ON/OFF)
    { 0xE042, DECOD_TARGET_DME, 0, "MUTE_MR", "STAT_MUTE_MR_EIN", "Mute", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 190 csv: digital / bitfield (ON/OFF)
    { 0xE04D, DECOD_TARGET_DME, 0, "AUDIO_INTERNE_TEMPERATUR_MR", "STAT_INTERNE_TEMPERATUR_WERT", "Interne temperatura", 0, 2, 0x0000, true, false, 1.0, 10.0, 0.0 }, // linha 191 csv: digital / bitfield (ON/OFF)
    { 0xE051, DECOD_TARGET_DME, 0, "HECK_LAUTSPRECHER_EIN_AUS_MR", "STAT_HECK_LAUTSPRECHER_EIN_AUS", "Heck lautsprecher aus", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 192 csv: digital / bitfield (ON/OFF)
    { 0xE064, DECOD_TARGET_DME, 0, "TANKGEBER", "STAT_TANKINHALT_WERT", "Tanque inhalt", 0, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 193 csv: valor = bruto * 1.0 / 1000.0
    { 0xE064, DECOD_TARGET_DME, 0, "TANKGEBER", "STAT_GEBERWIDERSTAND_WERT", "Geberwiderstand", 2, 2, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 194 csv: valor = bruto (sem escala)
    { 0xE070, DECOD_TARGET_DME, 0, "RDC_SG_AUSGABE_MR", "STAT_BAT_RDC_SENSOR_VORN_WARN_MR", "Bat rdc sensor dianteiro warn", 2, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 195 csv: valor = bruto (sem escala)
    { 0xE070, DECOD_TARGET_DME, 0, "RDC_SG_AUSGABE_MR", "STAT_BAT_RDC_SENSOR_HINTEN_WARN_MR", "Bat rdc sensor traseiro warn", 3, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 196 csv: valor = bruto (sem escala)
    { 0xE070, DECOD_TARGET_DME, 0, "RDC_SG_AUSGABE_MR", "STAT_REIFEN_DRUCK_VORN_WERT", "Reifen pressao dianteiro", 4, 1, 0x0000, false, false, 2.0, 100.0, 0.0 }, // linha 197 csv: valor = bruto * 2.0 / 100.0
    { 0xE070, DECOD_TARGET_DME, 0, "RDC_SG_AUSGABE_MR", "STAT_REIFEN_DRUCK_HINTEN_WERT", "Reifen pressao traseiro", 5, 1, 0x0000, false, false, 2.0, 100.0, 0.0 }, // linha 198 csv: valor = bruto * 2.0 / 100.0
    { 0xE070, DECOD_TARGET_DME, 0, "RDC_SG_AUSGABE_MR", "STAT_TEMP_VORN_WERT", "Temperatura dianteiro", 6, 1, 0x0000, false, false, 1.0, 1.0, -50.0 }, // linha 199 csv: valor = bruto * 1.0 / 1.0 + -50.0
    { 0xE070, DECOD_TARGET_DME, 0, "RDC_SG_AUSGABE_MR", "STAT_TEMP_HINTEN_WERT", "Temperatura traseiro", 7, 1, 0x0000, false, false, 1.0, 1.0, -50.0 }, // linha 200 csv: valor = bruto * 1.0 / 1.0 + -50.0
    { 0xE070, DECOD_TARGET_DME, 0, "RDC_SG_AUSGABE_MR", "STAT_TRANSMITTER_ID_VORN_MR_WERT", "Transmitter id dianteiro", 8, 4, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 201 csv: valor = bruto (sem escala)
    { 0xE070, DECOD_TARGET_DME, 0, "RDC_SG_AUSGABE_MR", "STAT_TRANSMITTER_ID_HINTEN_MR_WERT", "Transmitter id traseiro", 12, 4, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 202 csv: valor = bruto (sem escala)
    { 0xE092, DECOD_TARGET_DME, 0, "FERNLICHT_MR", "STAT_FERNLICHT_PWM_WERT", "Farol alto pwm", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 203 csv: valor = bruto (sem escala)
    { 0xE093, DECOD_TARGET_DME, 0, "STANDLICHT_MR", "STAT_STANDLICHT_VORN_1_EIN", "Luz de posicao dianteiro 1", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 204 csv: valor = bruto (sem escala)
    { 0xE093, DECOD_TARGET_DME, 0, "STANDLICHT_MR", "STAT_STANDLICHT_VORN_2_EIN", "Luz de posicao dianteiro 2", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 205 csv: valor = bruto (sem escala)
    { 0xE095, DECOD_TARGET_DME, 0, "RUECKLICHT_MR", "STAT_RUECKLICHT_PWM_WERT", "Ruecklicht pwm", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 206 csv: valor = bruto (sem escala)
    { 0xE096, DECOD_TARGET_DME, 0, "KENNZEICHENBELEUCHTUNG_MR", "STAT_KENNZEICHENLEUCHTE_EIN", "Kennzeichenleuchte", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 207 csv: valor = bruto (sem escala)
    { 0xE097, DECOD_TARGET_DME, 0, "GRIFFHEIZUNG_MR", "STAT_GRIFFHEIZUNG_LINKS_PWM_WERT", "Griffheizung esquerdo pwm", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 208 csv: valor = bruto (sem escala)
    { 0xE097, DECOD_TARGET_DME, 0, "GRIFFHEIZUNG_MR", "STAT_GRIFFHEIZUNG_RECHTS_PWM_WERT", "Griffheizung direito pwm", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 209 csv: valor = bruto (sem escala)
    { 0xE098, DECOD_TARGET_DME, 0, "TANKGEBER_MR", "STAT_TANKGEBER_ROH_WERT", "Sensor de nivel do tanque roh", 0, 1, 0x0000, false, false, 19.6, 1.0, 0.0 }, // linha 210 csv: valor = bruto * 19.6 / 1.0
    { 0xE098, DECOD_TARGET_DME, 0, "TANKGEBER_MR", "STAT_FUELLSTAND_TANK_WERT", "Combustivel lstand tanque", 1, 2, 0x0000, false, false, 0.05, 1.0, 0.0 }, // linha 211 csv: valor = bruto * 0.05 / 1.0
    { 0xE099, DECOD_TARGET_DME, 0, "STECKDOSE_MR", "STAT_STECKDOSE_EIN", "Steckdose", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 212 csv: valor = bruto (sem escala)
    { 0xE099, DECOD_TARGET_DME, 0, "STECKDOSE_MR", "STAT_STECKDOSE_STROM_WERT", "Steckdose strom", 1, 2, 0x0000, true, false, 1.0, 1.0, 0.0 }, // linha 213 csv: valor = bruto (sem escala)
    { 0xE099, DECOD_TARGET_DME, 0, "STECKDOSE_MR", "STAT_STECKDOSE_SPANNUNG_WERT", "Steckdose tensao", 3, 1, 0x0000, false, false, 0.1, 1.0, 0.0 }, // linha 214 csv: valor = bruto * 0.1 / 1.0
    { 0xE09D, DECOD_TARGET_DME, 0, "BREMSSCHALTER_MR", "STAT_BREMSS_HAND_EIN", "Interruptor de freio manete", 2, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 215 csv: valor = bruto (sem escala)
    { 0xE09D, DECOD_TARGET_DME, 0, "BREMSSCHALTER_MR", "STAT_BREMSS_FUSS_EIN", "Interruptor de freio pedal", 3, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 216 csv: valor = bruto (sem escala)
    { 0xE09E, DECOD_TARGET_DME, 0, "LADEKONTROLLLEUCHTE_MR", "STAT_KL_61_WERT", "Kl 61", 0, 1, 0x0000, false, false, 0.1, 1.0, 0.0 }, // linha 217 csv: valor = bruto * 0.1 / 1.0
    { 0xE0A0, DECOD_TARGET_DME, 0, "AUSSENTEMPERATUR_MR", "STAT_AUSSENTEMP_ROH_WERT", "Aussentemperatura roh", 0, 1, 0x0000, false, false, 19.6, 1.0, 0.0 }, // linha 218 csv: valor = bruto * 19.6 / 1.0
    { 0xE0A0, DECOD_TARGET_DME, 0, "AUSSENTEMPERATUR_MR", "STAT_AUSSENTEMP_WERT", "Aussentemperatura", 1, 1, 0x0000, false, false, 0.5, 1.0, -40.0 }, // linha 219 csv: valor = bruto * 0.5 / 1.0 + -40.0
    { 0xE0A1, DECOD_TARGET_DME, 0, "FERNLICHT_EINGANG_MR", "STAT_FERNLICHT_EINGANG_EIN", "Farol alto entrada", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 220 csv: valor = bruto (sem escala)
    { 0xE0A2, DECOD_TARGET_DME, 0, "BLINKER_EINGANG_MR", "STAT_BLINKER_EINGANG_LINKS_EIN", "Pisca entrada esquerdo", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 221 csv: valor = bruto (sem escala)
    { 0xE0A2, DECOD_TARGET_DME, 0, "BLINKER_EINGANG_MR", "STAT_BLINKER_EINGANG_RECHTS_EIN", "Pisca entrada direito", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 222 csv: valor = bruto (sem escala)
    { 0xE0A2, DECOD_TARGET_DME, 0, "BLINKER_EINGANG_MR", "STAT_BLINKER_EINGANG_RUECKSTELLUNG_EIN", "Pisca entrada rueckstellung", 2, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 223 csv: valor = bruto (sem escala)
    { 0xE0A2, DECOD_TARGET_DME, 0, "BLINKER_EINGANG_MR", "STAT_BLINKER_EINGANG_WARNBLINKEN_EIN", "Pisca entrada warnpisca", 3, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 224 csv: valor = bruto (sem escala)
    { 0xE0A3, DECOD_TARGET_DME, 0, "HUPE_EINGANG_MR", "STAT_HUPE_EINGANG_EIN", "Buzina entrada", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 225 csv: valor = bruto (sem escala)
    { 0xE0B5, DECOD_TARGET_ABS, 0, "ABS_VARIANTENCODIERUNG_MR", "STAT_VARIANTE", "Variante e", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 226 csv: digital / bitfield (ON/OFF)
    { 0xE0C1, DECOD_TARGET_DME, 0, "DWA_INT_BATTERIE_MR", "STAT_INT_BATTERIE_MR", "Int bateria", 0, 1, 0x0000, true, false, 1.0, 1.0, 0.0 }, // linha 227 csv: valor = bruto (sem escala)
    { 0xE0C1, DECOD_TARGET_DME, 0, "DWA_INT_BATTERIE_MR", "STAT_INT_BATTERIE_SPANNUNG_MR_WERT", "Int bateria tensao", 1, 1, 0x0000, false, false, 1.0, 10.0, 0.0 }, // linha 228 csv: valor = bruto * 1.0 / 10.0
    { 0xE0C2, DECOD_TARGET_DME, 0, "DWA_NEIGUNG_MR", "STAT_NEIGUNG_ZUSTAND_MR", "Inclinacao zustand", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 229 csv: valor = bruto (sem escala)
    { 0xE0C2, DECOD_TARGET_DME, 0, "DWA_NEIGUNG_MR", "STAT_NEIGUNG_X_ASOLUT_MR_WERT", "Inclinacao x asolut", 1, 2, 0x0000, true, false, 1.0, 10.0, 0.0 }, // linha 230 csv: valor = bruto * 1.0 / 10.0
    { 0xE0C2, DECOD_TARGET_DME, 0, "DWA_NEIGUNG_MR", "STAT_NEIGUNG_Y_ASOLUT_MR_WERT", "Inclinacao y asolut", 3, 2, 0x0000, true, false, 1.0, 10.0, 0.0 }, // linha 231 csv: valor = bruto * 1.0 / 10.0
    { 0xE0C2, DECOD_TARGET_DME, 0, "DWA_NEIGUNG_MR", "STAT_NEIGUNG_Z_ASOLUT_MR_WERT", "Inclinacao z asolut", 5, 2, 0x0000, true, false, 1.0, 10.0, 0.0 }, // linha 232 csv: valor = bruto * 1.0 / 10.0
    { 0xE0C2, DECOD_TARGET_DME, 0, "DWA_NEIGUNG_MR", "STAT_NEIGUNG_X_RELATIV_MR_WERT", "Inclinacao x relativ", 7, 1, 0x0000, true, false, 1.0, 10.0, 0.0 }, // linha 233 csv: valor = bruto * 1.0 / 10.0
    { 0xE0C2, DECOD_TARGET_DME, 0, "DWA_NEIGUNG_MR", "STAT_NEIGUNG_Y_RELATIV_MR_WERT", "Inclinacao y relativ", 8, 1, 0x0000, true, false, 1.0, 10.0, 0.0 }, // linha 234 csv: valor = bruto * 1.0 / 10.0
    { 0xE0C2, DECOD_TARGET_DME, 0, "DWA_NEIGUNG_MR", "STAT_NEIGUNG_Z_RELATIV_MR_WERT", "Inclinacao z relativ", 9, 1, 0x0000, true, false, 1.0, 10.0, 0.0 }, // linha 235 csv: valor = bruto * 1.0 / 10.0
    { 0xE0C5, DECOD_TARGET_DME, 0, "DWA_FERNBEDIENUNG_MR", "STAT_FERNB_ANZ_MR_WERT", "Fernb anz", 2, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 236 csv: valor = bruto (sem escala)
    { 0xE0C8, DECOD_TARGET_DME, 0, "DWA_ALARM_MR", "STAT_DWA_ALARM_MR", "Dwa alarm", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 237 csv: valor = bruto (sem escala)
    { 0xE0C8, DECOD_TARGET_DME, 0, "DWA_ALARM_MR", "STAT_DWA_ANZ_AALARMS_MR_WERT", "Dwa anz aalarms", 1, 2, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 238 csv: valor = bruto (sem escala)
    { 0xE0C9, DECOD_TARGET_DME, 0, "ZV_STATUS_MR", "STAT_ZV_MR", "Zv", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 239 csv: valor = bruto (sem escala)
    { 0xE0C9, DECOD_TARGET_DME, 0, "ZV_STATUS_MR", "STAT_ZV_TASTER_MR", "Zv botao", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 240 csv: valor = bruto (sem escala)
    { 0xE0DD, DECOD_TARGET_ABS, 0, "ABS_RADGESCHWINDIGKEIT_MR", "STAT_GESCHWINDIGKEIT_RAD_VORNE_WERT", "Velocidade roda dianteiro", 0, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 241 csv: valor = bruto * 1.0 / 100.0
    { 0xE0DD, DECOD_TARGET_ABS, 0, "ABS_RADGESCHWINDIGKEIT_MR", "STAT_GESCHWINDIGKEIT_RAD_HINTEN_WERT", "Velocidade roda traseiro", 2, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 242 csv: valor = bruto * 1.0 / 100.0
    { 0xE0DD, DECOD_TARGET_ABS, 0, "ABS_RADGESCHWINDIGKEIT_MR", "STAT_GESCHWINDIGKEIT_FZG_WERT", "Velocidade veiculo", 4, 2, 0x0000, false, false, 1.0, 100.0, 0.0 }, // linha 243 csv: valor = bruto * 1.0 / 100.0
    { 0xE0DE, DECOD_TARGET_ABS, 0, "ABS_DRUCKSENSOREN_MR", "STAT_DRUCK_STEUERKREIS_VORNE_WERT", "Pressao circuito de comando dianteiro", 0, 2, 0x0000, true, false, 1.0, 100.0, 0.0 }, // linha 244 csv: valor = bruto * 1.0 / 100.0
    { 0xE0DE, DECOD_TARGET_ABS, 0, "ABS_DRUCKSENSOREN_MR", "STAT_DRUCK_STEUERKREIS_HINTEN_WERT", "Pressao circuito de comando traseiro", 2, 2, 0x0000, true, false, 1.0, 100.0, 0.0 }, // linha 245 csv: valor = bruto * 1.0 / 100.0
    { 0xE0DE, DECOD_TARGET_ABS, 0, "ABS_DRUCKSENSOREN_MR", "STAT_DRUCK_RADKREIS_VORNE_WERT", "Pressao circuito de roda dianteiro", 4, 2, 0x0000, true, false, 1.0, 100.0, 0.0 }, // linha 246 csv: valor = bruto * 1.0 / 100.0
    { 0xE0DE, DECOD_TARGET_ABS, 0, "ABS_DRUCKSENSOREN_MR", "STAT_DRUCK_RADKREIS_HINTEN_WERT", "Pressao circuito de roda traseiro", 6, 2, 0x0000, true, false, 1.0, 100.0, 0.0 }, // linha 247 csv: valor = bruto * 1.0 / 100.0
    { 0xE0E0, DECOD_TARGET_ABS, 0, "ABS_BREMSEN_MR", "STAT_BREMSEN", "Freios", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 248 csv: valor = bruto (sem escala)
    { 0xE0E2, DECOD_TARGET_ABS, 0, "ABS_BATT_SPANNUNG_MR", "STAT_SPANNUNG_WERT", "Tensao", 0, 2, 0x0000, false, false, 1.0, 1000.0, 0.0 }, // linha 249 csv: valor = bruto * 1.0 / 1000.0
    { 0xE101, DECOD_TARGET_DME, 0, "ZUSATZSCHEINWERFER_EINGANG_MR", "STAT_ZSW_ANSTEUERUNG_EINGANG_EIN", "Zsw acionamento entrada", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 250 csv: valor = bruto (sem escala)
    { 0xE105, DECOD_TARGET_DME, 0, "WINDSCHILD_MR", "STAT_TASTER_NAVIFACH_EIN", "Botao navifach", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 251 csv: digital / bitfield (ON/OFF)
    { 0xE108, DECOD_TARGET_DME, 0, "SITZHEIZUNG_EINGANG_MR", "STAT_SITZHEIZUNG_FAHRER_EINGANG_MR", "Sitzheizung fahrer entrada", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 252 csv: valor = bruto (sem escala)
    { 0xE108, DECOD_TARGET_DME, 0, "SITZHEIZUNG_EINGANG_MR", "STAT_SITZHEIZUNG_SOZIA__EINGANG_MR", "Sitzheizung sozia entrada", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 253 csv: valor = bruto (sem escala)
    { 0xE10A, DECOD_TARGET_DME, 0, "ABBLEND_FERNLICHT_EINGANG_MR", "STAT_FERNLICHT_EINGANG_EIN", "Farol alto entrada", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 254 csv: valor = bruto (sem escala)
    { 0xE10C, DECOD_TARGET_DME, 0, "BREMSLICHT_TOPCASE_EINGANG_MR", "STAT_BREMSSCHALTER_HAND_EINGANG_EIN", "Interruptor de freio manete entrada", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 255 csv: valor = bruto (sem escala)
    { 0xE10C, DECOD_TARGET_DME, 0, "BREMSLICHT_TOPCASE_EINGANG_MR", "STAT_BREMSSCHALTER_FUSS_EINGANG_EIN", "Interruptor de freio pedal entrada", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 256 csv: valor = bruto (sem escala)
    { 0xE110, DECOD_TARGET_DME, 0, "VORFELD_BEL_MR", "STAT_VORFELD_BEL_MR", "Vorfeld bel", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 257 csv: valor = bruto (sem escala)
    { 0xE11B, DECOD_TARGET_DME, 0, "PHOTOSENSOR_MR", "STAT_PHOTOSENS_WERT", "Photosens", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 258 csv: valor = bruto (sem escala)
    { 0xE11C, DECOD_TARGET_DME, 0, "WECKLEITUNG_DIGITAL_MR", "STAT_WECKLEITUNG_DIGITAL_EIN", "Weckleitung digital", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 259 csv: valor = bruto (sem escala)
    { 0xE11D, DECOD_TARGET_DME, 0, "TEMPERATUR_DISPLAY_MR", "STAT_TEMPERATUR_DISPLAY_WERT", "Temperatura painel", 0, 1, 0x0000, true, false, 1.0, 1.0, 0.0 }, // linha 260 csv: valor = bruto (sem escala)
    { 0xE11E, DECOD_TARGET_KOMBI, 0, "KOMBI_TASTER_MR", "STAT_KOMBI_TASTER", "Painel botao", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 261 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_TASTE_BLINKER_LI", "Tecla pisca li", 0, 2, 0x0010, false, false, 1.0, 1.0, 0.0 }, // linha 262 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_TASTE_BLINKER_RE", "Tecla pisca re", 0, 2, 0x0020, false, false, 1.0, 1.0, 0.0 }, // linha 263 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_TASTE_BLINKER_RUECKSTELL", "Tecla pisca rueckstell", 0, 2, 0x0040, false, false, 1.0, 1.0, 0.0 }, // linha 264 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_TASTE_FERNLICHT", "Tecla farol alto", 0, 2, 0x0200, false, false, 1.0, 1.0, 0.0 }, // linha 265 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_TASTE_HORN", "Tecla horn", 0, 2, 0x0080, false, false, 1.0, 1.0, 0.0 }, // linha 266 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_TASTE_LI", "Tecla li", 0, 2, 0x4000, false, false, 1.0, 1.0, 0.0 }, // linha 267 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_TASTE_RE", "Tecla re", 0, 2, 0x0004, false, false, 1.0, 1.0, 0.0 }, // linha 268 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_TASTE_TEMPOMAT_BESCHLEUNIGEN", "Tecla temperatura omat beschleunigen", 0, 2, 0x0800, false, false, 1.0, 1.0, 0.0 }, // linha 269 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_TASTE_TEMPOMAT_EIN", "Tecla temperatura omat", 0, 2, 0x0008, false, false, 1.0, 1.0, 0.0 }, // linha 270 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_TASTE_TEMPOMAT_VERZOEGERN", "Tecla temperatura omat verzoegern", 0, 2, 0x0400, false, false, 1.0, 1.0, 0.0 }, // linha 271 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_WIPPE_LI_AB", "Wippe li ab", 0, 2, 0x1000, false, false, 1.0, 1.0, 0.0 }, // linha 272 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_WIPPE_LI_AUF", "Wippe li auf", 0, 2, 0x2000, false, false, 1.0, 1.0, 0.0 }, // linha 273 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_WIPPE_RE_AB", "Wippe re ab", 0, 2, 0x0001, false, false, 1.0, 1.0, 0.0 }, // linha 274 csv: valor = bruto (sem escala)
    { 0xE120, DECOD_TARGET_DME, 0, "LIN_SCHALTERBLOCK_LINKS_MR", "STAT_WIPPE_RE_AUF", "Wippe re auf", 0, 2, 0x0002, false, false, 1.0, 1.0, 0.0 }, // linha 275 csv: valor = bruto (sem escala)
    { 0xE121, DECOD_TARGET_DME, 0, "LIN_MMC_BEDIENUNG_MR", "STAT_MMC_BEDIENUNG", "Mmc bedienung", 0, 1, 0x0002, false, false, 1.0, 1.0, 0.0 }, // linha 276 csv: valor = bruto (sem escala)
    { 0xE121, DECOD_TARGET_DME, 0, "LIN_MMC_BEDIENUNG_MR", "STAT_MMC_POSITION_WERT", "Mmc posicao", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 277 csv: valor = bruto (sem escala)
    { 0xE127, DECOD_TARGET_DME, 0, "GANG_ANZEIGE_MR", "STAT_GANG", "Gang", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 278 csv: valor = bruto (sem escala)
    { 0xE142, DECOD_TARGET_DME, 0, "BATTERIESPANNUNG_MR", "STAT_BATTERIESPANNUNG_WERT", "Tensao da bateria", 0, 1, 0x0000, false, false, 1.0, 10.0, 0.0 }, // linha 279 csv: valor = bruto * 1.0 / 10.0
    { 0xE183, DECOD_TARGET_DME, 0, "SLZ_ANALOG_IN_MR", "STAT_KL30_WERT", "Kl30", 0, 1, 0x0000, false, false, 1.0, 10.0, 0.0 }, // linha 280 csv: valor = bruto * 1.0 / 10.0
    { 0xE183, DECOD_TARGET_DME, 0, "SLZ_ANALOG_IN_MR", "STAT_KL15_WERT", "Kl15", 1, 1, 0x0000, false, false, 1.0, 10.0, 0.0 }, // linha 281 csv: valor = bruto * 1.0 / 10.0
    { 0xE185, DECOD_TARGET_DME, 0, "SLZ_FERNBEDIENUNG_MR", "STAT_FB_BATTERIE", "Fb bateria", 2, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 282 csv: digital / bitfield (ON/OFF)
    { 0xE198, DECOD_TARGET_ABS, 0, "ABS_TASTER_MR", "STAT_TASTER_EIN", "Botao", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 283 csv: digital / bitfield (ON/OFF)
    { 0xE199, DECOD_TARGET_DME, 0, "SCHRAEGLAGE_MR", "STAT_SCHRAEGLAGE_WERT", "Angulo de inclinacao", 0, 2, 0x0000, false, false, 90.0, 2048.0, -90.0 }, // linha 284 csv: valor = bruto * 90.0 / 2048.0 + -90.0
    { 0xE1C8, DECOD_TARGET_DME, 0, "EINGANG_FERNLICHT", "STAT_EINGANG_FERNLICHT", "Entrada farol alto", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 285 csv: digital / bitfield (ON/OFF)
    { 0xE1C9, DECOD_TARGET_DME, 0, "STATUS_EINGANG_BLINKER_SCHALTER_MR", "STAT_EINGANG_BLINKER_RECHTS_SCHALTER", "Entrada pisca direito interruptor", 1, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 286 csv: digital / bitfield (ON/OFF)
    { 0xE1DA, DECOD_TARGET_DME, 0, "HELLIGKEITSSENSOR_ADC", "STAT_HELLIGKEIT_IN_PROZENT_WERT", "Luminosidade in prozent", 2, 1, 0x0000, false, false, 1.0, 2.0, 0.0 }, // linha 287 csv: valor = bruto * 1.0 / 2.0
    { 0xE1E1, DECOD_TARGET_DME, 0, "VOLUMEAUDIO_MR", "STAT_VOLUMEAUDIO_WERT", "Volumeaudio", 0, 1, 0x0000, false, false, 1.0, 1.0, 0.0 }, // linha 288 csv: valor = bruto (sem escala)
    { 0xE225, DECOD_TARGET_DME, 0, "TANKANZEIGE_MR_ISO", "STAT_TANKINHALT_KOMBIINTERN_WERT", "Tanque inhalt painel intern", 2, 2, 0x0000, false, false, 1.0, 10.0, 0.0 }, // linha 289 csv: valor = bruto * 1.0 / 10.0
    { 0xF150, DECOD_TARGET_DME, 0, "ECU_ID", "ECU_ID", "Ecu id", 0, 3, 0x0000, false, true, 1.0, 1.0, 0.0 }, // linha 290 csv: texto/bytes crus (sem escala numerica)
    { 0xF18A, DECOD_TARGET_DME, 0, "ECU_ID_MANUFACTURER", "ECU_ID_MANUFACTURER", "Ecu id fabricante", 0, 3, 0x0000, false, true, 1.0, 1.0, 0.0 }, // linha 291 csv: valor = bruto (sem escala)
    { 0xF18B, DECOD_TARGET_DME, 0, "ECU_ID_MANUFACTURER_DATE", "ECU_ID_MANUFACTURER_DATE", "Ecu id fabricante data", 0, 3, 0x0000, false, true, 1.0, 1.0, 0.0 }, // linha 292 csv: texto/bytes crus (sem escala numerica)
    { 0xF18C, DECOD_TARGET_DME, 0, "ECU_ID_SN", "ECU_ID_SN", "Ecu id sn", 0, 10, 0x0000, false, true, 1.0, 1.0, 0.0 }, // linha 293 csv: texto/bytes crus (sem escala numerica)
    { 0xF18C, DECOD_TARGET_DME, 0, "ECU_ID_SN", "ECU_ID_SN", "Ecu id sn", 0, 3, 0x0000, false, true, 1.0, 1.0, 0.0 }, // linha 294 csv: texto/bytes crus (sem escala numerica)

};

#define N_SIGNALS (sizeof(g_decod_table) / sizeof(g_decod_table[0]))

// ---- Habilitacao em tempo de execucao (comandos do Pi pelo link_uart) ----
// g_en[] comeca com o campo "enabled" da tabela, trocado pelos DIDs que esta DME
// responde (Log_data: 0x6400, 0x6403, 0x6413, 0x6493). O Pi liga/desliga qualquer
// DID com "#DID <hex> <0|1>"; "#DIDS" lista os ligados. Nao persiste apos reset.
static uint8_t g_en[N_SIGNALS];
static uint8_t falhas[N_SIGNALS];
static uint8_t mudo[N_SIGNALS];
static uint8_t s_len[N_SIGNALS];      // tamanho da resposta de cada DID, aprendido no pedido simples
static uint8_t s_grupo_off[4];        // 1 = a ECU recusou o pedido agrupado: volta ao pedido simples
static bool g_en_ok = false;
static const uint16_t k_dids_padrao[] = { 0x6400, 0x6403, 0x6413, 0x6493, 0xE0DD };  // 01/12: agenda por tempo (marcha 300 ms, temperaturas 1 s com fase de 150 ms)

static void decod_en_init(void)
{
    if (g_en_ok) return;
    for (size_t i = 0; i < N_SIGNALS; i++) {
        g_en[i] = 0;
        for (size_t k = 0; k < sizeof k_dids_padrao / sizeof k_dids_padrao[0]; k++)
            if (g_decod_table[i].did == k_dids_padrao[k] && !g_decod_table[i].is_text) g_en[i] = 1;
    }
    g_en_ok = true;
}

int decod_set_did(uint16_t did, int en)
{
    decod_en_init();
    int n = 0;
    for (size_t i = 0; i < N_SIGNALS; i++)
        if (g_decod_table[i].did == did) { g_en[i] = en ? 1 : 0; falhas[i] = 0; mudo[i] = 0; n++; }
    memset(s_grupo_off, 0, sizeof(s_grupo_off));   // lista mudou: tenta agrupar de novo
    return n;
}

int decod_list_dids(char *buf, int len)
{
    decod_en_init();
    int p = 0; uint16_t ult = 0;
    for (size_t i = 0; i < N_SIGNALS && p < len - 6; i++)
        if (g_en[i] && g_decod_table[i].did != ult) {
            ult = g_decod_table[i].did;
            p += snprintf(buf + p, len - p, ",%04X", ult);
        }
    if (p == 0 && len) buf[0] = 0;
    return p;
}

// ----------------------------------------------------------------------------
//  Cadencia entre leituras de DIDs distintos (evita saturar o barramento)
// ----------------------------------------------------------------------------
#define DECOD_DID_GAP_MS      0     // pausa entre DIDs dentro do mesmo ciclo
#define DECOD_CYCLE_GAP_MS    0     // pausa no fim da volta completa
// Os dois acima eram 5 e 20 ms ("evitar saturar o barramento"). Medido no
// Log_016: o barramento fica 2,2% ocupado (39 frames de ~0,22 ms em 387 ms
// de ciclo). Nao ha o que saturar - eram 65 ms por volta comprados a troco
// de nada. Se algum dia der erro de bus, o lugar de resolver e o TEC/REC,
// nao um sleep cego aqui.

// ----------------------------------------------------------------------------
//  MODO SOLO - um DID so na roda, para medir o teto real daquele sinal.
//
//  0x0000 = desligado, roda a tabela inteira (uso normal).
//  0xNNNN = ignora todos os outros DIDs e fica pedindo so este, em loop.
//
//  Serve para responder "quanto esse sinal daria se nao estivesse na fila
//  atras dos outros?". Com os gaps em zero, o ciclo passa a ser praticamente
//  o RTT puro do DID + o printf dos sinais dele.
//
//  Previsao a partir do Log_016 (rtt medio por DID):
//     0x6403 rpm             36,9 ms  ->  ~27 Hz
//     0xE0DE pressao freio   23,0 ms  ->  ~43 Hz
//     0xE0DD velocidades     40,7 ms  ->  ~25 Hz
//
//  NAO deixe ligado para captura de dados do MPC - so um sinal sai no CSV.
//
//  ATENCAO: se o DID escolhido aqui nao estiver entre os habilitados em
//  g_decod_table[], NENHUM pedido sai no barramento e o ciclo vira um laco
//  vazio - foi o que causou o task_wdt em IDLE0 (ver nota no fim do ciclo).
// ----------------------------------------------------------------------------
#define DECOD_SOLO_DID        0x0000
#define DECOD_BUF_SIZE        128

// --- Auto-desativacao de DIDs mudos -----------------------------------
// Um DID que nao existe nesta ECU custa ~500 ms de timeout POR CICLO. Com
// algumas dezenas deles habilitados "para testar", o ciclo vai de milissegundos
// para dezenas de segundos e o modo ativo fica mais lento que o passivo.
// Depois de DECOD_MAX_FALHAS tentativas seguidas sem resposta, o DID sai da
// roda. De DECOD_RETRY_CICLOS em DECOD_RETRY_CICLOS ele ganha uma nova chance,
// porque alguns DIDs so respondem com o motor girando ou em outra sessao.
#define DECOD_MAX_FALHAS      3
#define DECOD_RETRY_CICLOS    200

// ----------------------------------------------------------------------------
//  Leitura big-endian de um campo de ate 4 bytes, com sign-extend opcional.
// ----------------------------------------------------------------------------
static int64_t decod_read_be(const uint8_t *buf, int len, int offset, int size, bool is_signed)
{
    if (offset < 0 || size <= 0 || size > 4 || offset + size > len) return 0;

    uint32_t raw = 0;
    for (int i = 0; i < size; i++) {
        raw = (raw << 8) | buf[offset + i];
    }

    if (is_signed) {
        int shift = 32 - size * 8;
        return (int64_t)(((int32_t)(raw << shift)) >> shift);
    }
    return (int64_t)raw;
}

// ----------------------------------------------------------------------------
//  Decodifica e loga um sinal, dado o payload ja lido do DID correspondente.
// ----------------------------------------------------------------------------
static void decod_print_signal_ecu(const decod_signal_t *s, const uint8_t *buf, int len,
                                   const char *ecu, uint32_t t_ms)
{
    if ((int)s->byte_offset + (int)s->tamanho > len) {
        ESP_LOGW(TAG, "  0x%04X %-45s payload curto (%d B recebidos, precisa >= %d B)",
                 s->did, s->sinal_pt, len, s->byte_offset + s->tamanho);
        return;
    }

    if (s->is_text) {
        char txt[24] = {0};
        int n = s->tamanho < (int)sizeof(txt) - 1 ? s->tamanho : (int)sizeof(txt) - 1;
        bool printable = true;
        for (int i = 0; i < n; i++) {
            uint8_t c = buf[s->byte_offset + i];
            if (c < 0x20 || c > 0x7E) { printable = false; break; }
            txt[i] = (char)c;
        }
        if (printable) {
            txt[n] = 0;
            ESP_LOGI(TAG, "  0x%04X %-45s = \"%s\"", s->did, s->sinal_pt, txt);
        } else {
            char hex[64] = {0};
            int pos = 0;
            for (int i = 0; i < s->tamanho && pos < (int)sizeof(hex) - 4; i++) {
                pos += snprintf(&hex[pos], sizeof(hex) - pos, "%02X ", buf[s->byte_offset + i]);
            }
            ESP_LOGI(TAG, "  0x%04X %-45s = %s", s->did, s->sinal_pt, hex);
        }
        return;
    }

    int64_t raw = decod_read_be(buf, len, s->byte_offset, s->tamanho, s->is_signed);

    if (s->bitmask != 0) {
        int shift = 0;
        uint16_t m = s->bitmask;
        while (m && !(m & 1)) { m >>= 1; shift++; }
        raw = ((uint32_t)raw & s->bitmask) >> shift;
    }

    double value = (double)raw * s->factor1 / s->factor2 + s->offset_val;

    bool inteiro = (s->factor1 == 1.0 && s->factor2 == 1.0 && s->offset_val == 0.0);
    if (inteiro) {
        ESP_LOGI(TAG, "  0x%04X %-45s = %lld", s->did, s->sinal_pt, (long long)raw);
    } else {
        ESP_LOGI(TAG, "  0x%04X %-45s = %.4f", s->did, s->sinal_pt, value);
    }
    csv_out_signal(ecu, s->did, s->tabela, s->sinal_original, value, inteiro, (long long)raw, t_ms);
}

// Compatibilidade: modo ativo nao tem nome de ECU por frame, e sempre a DME.
static void decod_print_signal(const decod_signal_t *s, const uint8_t *buf, int len,
                               uint32_t t_ms)
{
    decod_print_signal_ecu(s, buf, len, "DME", t_ms);
}

// ----------------------------------------------------------------------------
//  Task principal: percorre a tabela agrupando por DID (a tabela ja vem
//  agrupada, na ordem do CSV de origem), le cada DID com pelo menos 1 sinal
//  habilitado, e decodifica/loga os sinais habilitados daquele grupo.
// ----------------------------------------------------------------------------
// ---- Agendamento da DME e pedido agrupado do ABS/painel (01/12/2026) -------------------
// DME: atende um DID por pedido (~30-50 ms cada). Os sinais rapidos vao em todo ciclo, os
// lentos de tempos em tempos. Padrao: 6403 rotacao e 6493 injecao = 1; 6413 marcha = 2;
// 6400 temperaturas = 10; demais = 5. O Pi muda com "#PER <did hex> <ciclos>".
// ABS e painel aceitam varios DIDs num pedido 0x22 so: um pedido por ECU por ciclo. O
// tamanho de cada bloco vem do pedido simples (a resposta nao declara tamanhos); se a
// resposta nao bater (tamanho ou ecos), a ECU volta ao pedido simples e o log avisa.
static int periodo_padrao_ms(uint16_t did)
{
    // Agenda da DME por TEMPO (ideia do Anderson, 01/12/2026). 0 = a cada volta (o mais rapido possivel).
    switch (did) {
    case 0x6403: case 0x6493: return 0;      // rotacao e injecao: toda vaga que sobrar
    case 0x6413: return 300;                 // marcha: ~3,3 Hz
    case 0x6400: return 1000;                // temperaturas: 1 Hz
    default: return 500;
    }
}

static uint16_t s_per_ms[N_SIGNALS];   // periodo em ms definido pelo Pi ("#PER"); 0 = padrao; 1 = toda volta
static int64_t  s_prox_us[N_SIGNALS];  // proximo pedido de cada DID (0 = ainda nao agendado)

// Defasagem inicial (ms): marcha e temperatura nunca caem na mesma volta no inicio e,
// como o proximo horario soma o periodo ao anterior, a fase se mantem (300 x 1000 ms).
static int fase_ms(uint16_t did) { return did == 0x6400 ? 150 : 0; }

static int per_de(size_t i)
{
    return s_per_ms[i] ? (s_per_ms[i] == 1 ? 0 : s_per_ms[i]) : periodo_padrao_ms(g_decod_table[i].did);
}

static void agenda_marca(size_t i, int64_t t0)
{
    int p = per_de(i);
    if (p == 0) return;
    s_prox_us[i] += (int64_t)p * 1000;
    if (s_prox_us[i] < t0) s_prox_us[i] = t0 + (int64_t)p * 1000;   // atrasou: realinha
}

int decod_set_periodo(uint16_t did, int per_ms)
{
    int n = 0;
    if (per_ms < 0) per_ms = 0;
    if (per_ms > 60000) per_ms = 60000;
    for (size_t i = 0; i < N_SIGNALS; i++)
        if (g_decod_table[i].did == did) { s_per_ms[i] = (uint16_t)(per_ms ? per_ms : 1); n++; }
    return n;
}

// ---- Contador por segundo ("$C"), 01/12/2026 ------------------------------------------
// Uma linha por segundo e por tarefa: pedidos, respostas ok, falhas, rtt medio e maximo e o
// maior intervalo entre duas respostas ok. Serve para ver se a ECU deixa de responder em
// rotacao alta. Formato: $C,<t_ms>,<DME|ABS>,ped=,ok=,falha=,rtt_med_ms=,rtt_max_ms=,gap_max_ms=
typedef struct { uint32_t ped, ok, falha; uint64_t soma_rtt; uint32_t max_rtt, gap_max; int64_t t_ult_ok, t_ini; } contador_t;
static contador_t s_cont[3];   // 1 = DME, 2 = ABS/painel
static void cont_reg(int k, bool ok, uint32_t rtt_us)
{
    contador_t *c = &s_cont[k]; int64_t agora = esp_timer_get_time();
    if (!c->t_ini) c->t_ini = agora;
    c->ped++;
    if (ok) {
        c->ok++; c->soma_rtt += rtt_us; if (rtt_us > c->max_rtt) c->max_rtt = rtt_us;
        if (c->t_ult_ok) { uint32_t g = (uint32_t)((agora - c->t_ult_ok) / 1000); if (g > c->gap_max) c->gap_max = g; }
        c->t_ult_ok = agora;
    } else c->falha++;
    if (agora - c->t_ini >= 1000000) {
        link_printf("$C,%lu,%s,ped=%lu,ok=%lu,falha=%lu,rtt_med_ms=%.1f,rtt_max_ms=%.1f,gap_max_ms=%lu\n",
                    (unsigned long)(agora / 1000), k == 1 ? "DME" : "ABS", (unsigned long)c->ped, (unsigned long)c->ok,
                    (unsigned long)c->falha, c->ok ? c->soma_rtt / 1000.0 / c->ok : 0.0, c->max_rtt / 1000.0,
                    (unsigned long)c->gap_max);
        int64_t u = c->t_ult_ok; memset(c, 0, sizeof *c); c->t_ini = agora; c->t_ult_ok = u;
    }
}

static bool na_vez(size_t i, uint32_t ciclo)
{
    (void)ciclo;
    if (g_decod_table[i].target != DECOD_TARGET_DME) return true;
    if (per_de(i) == 0) return true;
    int64_t agora = esp_timer_get_time();
    if (!s_prox_us[i]) s_prox_us[i] = agora + (int64_t)fase_ms(g_decod_table[i].did) * 1000;
    return agora >= s_prox_us[i];
}

static bool decod_agrupado(int alvo, const isotp_link_t *link, const char *nome,
                           uint8_t *feito, uint8_t *buf, size_t bufsz)
{
    if (s_grupo_off[alvo]) return false;
    uint16_t dids[UDS_MAX_DIDS_PER_REQ];
    size_t idx[UDS_MAX_DIDS_PER_REQ], n = 0, esperado = 0;
    for (size_t i = 0; i < N_SIGNALS && n < UDS_MAX_DIDS_PER_REQ;) {
        uint16_t did = g_decod_table[i].did;
        size_t j = i; bool en = false;
        while (j < N_SIGNALS && g_decod_table[j].did == did) { if (g_en[j]) en = true; j++; }
        if (en && g_decod_table[i].target == alvo && !mudo[i]) {
            if (!s_len[i]) return false;   // tamanho ainda nao aprendido: esta volta vai no simples
            dids[n] = did; idx[n] = i; n++;
            esperado += 2 + s_len[i];
        }
        i = j;
    }
    if (n < 2 || esperado > bufsz) return false;

    int64_t t0 = esp_timer_get_time();
    int r = uds_read_did_multi(link, dids, n, buf, bufsz);
    int64_t t1 = esp_timer_get_time();
    uint32_t t_rx = (uint32_t)(t1 / 1000);
    csv_out_timing(nome, 0xFFFF, (uint32_t)(t1 - t0), r > 0 ? r : 0, r == (int)esperado, t_rx);
    cont_reg(2, r == (int)esperado, (uint32_t)(t1 - t0));

    bool ok = (r == (int)esperado);
    for (size_t q = 0, pos = 0; ok && q < n; q++) {   // confere todos os ecos antes de publicar
        if (buf[pos] != (uint8_t)(dids[q] >> 8) || buf[pos + 1] != (uint8_t)(dids[q] & 0xFF)) ok = false;
        pos += 2 + s_len[idx[q]];
    }
    if (!ok) {
        s_grupo_off[alvo] = 1;
        ESP_LOGW(TAG, "%s: pedido agrupado de %u DIDs nao confere (r=%d, esperado %u) - "
                      "volta ao pedido simples", nome, (unsigned)n, r, (unsigned)esperado);
        return false;
    }
    for (size_t q = 0, pos = 0; q < n; q++) {
        size_t i = idx[q];
        for (size_t k = i; k < N_SIGNALS && g_decod_table[k].did == dids[q]; k++) {
            if (g_en[k]) decod_print_signal(&g_decod_table[k], buf + pos + 2, s_len[i], t_rx);
            feito[k] = 1;
        }
        pos += 2 + s_len[i];
    }
    return true;
}

// H2 (01/12/2026): duas tarefas em paralelo. arg = 1 -> so DME; arg = 2 -> ABS e painel.
// Cada uma tem filas de RX proprias (isotp_link_own_queue), entao o ABS processa enquanto a DME processa.
#define MASCARA_DME 1
#define MASCARA_OUTRAS 2
static void decod_task(void *arg)
{
    const int mascara = (int)(intptr_t)arg;
    vTaskDelay(pdMS_TO_TICKS(3000));

    isotp_link_t link_dme, link_abs, link_kombi;
    isotp_init_dme(&link_dme);
    isotp_init_abs(&link_abs);
    isotp_init_kombi(&link_kombi);
    link_dme.use_padding   = false;
    link_abs.use_padding   = false;
    link_kombi.use_padding = false;
    isotp_link_own_queue(&link_dme);
    isotp_link_own_queue(&link_abs);
    isotp_link_own_queue(&link_kombi);
    uint8_t *feito = calloc(N_SIGNALS, 1);

    uint8_t buf[DECOD_BUF_SIZE];

    // Estado por DID, indexado pela posicao do primeiro sinal daquele grupo.
    decod_en_init();
    uint32_t n_ciclo = 0;

    size_t n_enabled = 0;
    for (size_t i = 0; i < N_SIGNALS; i++) if (g_en[i]) n_enabled++;

    ESP_LOGI(TAG, "============================================================");
    ESP_LOGI(TAG, "  decod_logger - %u sinais na tabela, %u habilitados",
             (unsigned)N_SIGNALS, (unsigned)n_enabled);
#if DECOD_SOLO_DID
    ESP_LOGW(TAG, "  MODO SOLO: so o DID 0x%04X na roda - os outros estao fora",
             DECOD_SOLO_DID);
    ESP_LOGW(TAG, "  (isto e teste de teto de frequencia, nao captura para o MPC)");
#endif
    ESP_LOGI(TAG, "  gaps de cadencia: did=%d ms, ciclo=%d ms",
             DECOD_DID_GAP_MS, DECOD_CYCLE_GAP_MS);
    ESP_LOGI(TAG, "============================================================");

    if (n_enabled == 0) {
        ESP_LOGW(TAG, "Nenhum sinal habilitado (enabled=1) em g_decod_table[] - "
                      "edite decod_logger.c e reflasheie.");
    }

    while (1) {
        n_ciclo++;
        bool hora_de_retentar = (n_ciclo % DECOD_RETRY_CICLOS) == 0;
        bool algum_pedido = false;   // saiu alguma transacao UDS nesta volta?

        // ABS e painel: um pedido agrupado por ECU; o que for atendido nao volta no laco simples
        memset(feito, 0, N_SIGNALS);
        if (mascara & MASCARA_OUTRAS) {
            if (decod_agrupado(DECOD_TARGET_ABS,   &link_abs,   "ABS",   feito, buf, sizeof(buf))) algum_pedido = true;
            if (decod_agrupado(DECOD_TARGET_KOMBI, &link_kombi, "KOMBI", feito, buf, sizeof(buf))) algum_pedido = true;
        }

        size_t i = 0;
        while (i < N_SIGNALS) {
            uint16_t did = g_decod_table[i].did;

            size_t j = i;
            bool any_enabled = false;
            while (j < N_SIGNALS && g_decod_table[j].did == did) {
                if (g_en[j]) any_enabled = true;
                j++;
            }

            if (!any_enabled) { i = j; continue; }

#if DECOD_SOLO_DID
            // Modo solo: tudo que nao for o DID escolhido sai da roda.
            if (did != DECOD_SOLO_DID) { i = j; continue; }
#endif

            // DID ja marcado como mudo: pula sem gastar os ~500 ms do timeout
            if (mudo[i] && !hora_de_retentar) { i = j; continue; }
            if (feito[i]) { i = j; continue; }                          // ja veio no pedido agrupado
            { int m = g_decod_table[i].target == DECOD_TARGET_DME ? MASCARA_DME : MASCARA_OUTRAS;
              if (!(mascara & m)) { i = j; continue; } }                 // DID da outra tarefa
            if (!na_vez(i, n_ciclo) && !mudo[i]) { i = j; continue; }   // DME: sinal lento fora da vez
            if (mudo[i] && hora_de_retentar) {
                ESP_LOGD(TAG, "DID 0x%04X: nova tentativa apos %d ciclos",
                         did, DECOD_RETRY_CICLOS);
            }

            const isotp_link_t *link = &link_dme;
            if (g_decod_table[i].target == DECOD_TARGET_ABS)        link = &link_abs;
            else if (g_decod_table[i].target == DECOD_TARGET_KOMBI) link = &link_kombi;

            // --- MEDIDA DA VELOCIDADE DO BARRAMENTO ---------------------
            // t0/t1 cercam SO a transacao UDS (request + espera + reassembly
            // do ISO-TP). Fica de fora todo o custo de printf, que e o que
            // dominava o ciclo antes desta instrumentacao. t_rx e o carimbo
            // usado por todos os sinais deste DID - eles vieram do mesmo
            // payload, entao compartilham o mesmo instante.
            int64_t t0 = esp_timer_get_time();
            if (g_decod_table[i].target == DECOD_TARGET_DME) agenda_marca(i, t0);
            int r = uds_read_did(link, did, buf, sizeof(buf));
            int64_t t1 = esp_timer_get_time();
            uint32_t captura_us = uds_take_capture_overhead_us();
            algum_pedido = true;   // esta chamada bloqueia: o IDLE respira aqui

            uint32_t rtt_us = (uint32_t)(t1 - t0);
            if (captura_us <= rtt_us) rtt_us -= captura_us;
            uint32_t t_rx   = (uint32_t)(t1 / 1000);

            const char *ecu_nome = "DME";
            if (g_decod_table[i].target == DECOD_TARGET_ABS)        ecu_nome = "ABS";
            else if (g_decod_table[i].target == DECOD_TARGET_KOMBI) ecu_nome = "KOMBI";

            csv_out_timing(ecu_nome, did, rtt_us, r > 0 ? r : 0, r > 0, t_rx);
            cont_reg(g_decod_table[i].target == DECOD_TARGET_DME ? 1 : 2, r > 0, rtt_us);

            if (r <= 0) {
                if (++falhas[i] >= DECOD_MAX_FALHAS) {
                    if (!mudo[i]) {
                        ESP_LOGW(TAG, "DID 0x%04X mudo apos %d tentativas - fora da roda "
                                      "(nova chance a cada %d ciclos)",
                                 did, DECOD_MAX_FALHAS, DECOD_RETRY_CICLOS);
                    }
                    mudo[i] = 1;
                } else {
                    ESP_LOGW(TAG, "DID 0x%04X: sem resposta (r=%d, falha %u/%d)",
                             did, r, (unsigned)falhas[i], DECOD_MAX_FALHAS);
                }
            } else {
                if (mudo[i]) {
                    ESP_LOGI(TAG, "DID 0x%04X voltou a responder", did);
                }
                falhas[i] = 0;
                mudo[i]   = 0;
                s_len[i]  = (uint8_t)(r > 255 ? 255 : r);   // tamanho do bloco, usado no pedido agrupado
                for (size_t k = i; k < j; k++) {
                    if (g_en[k]) {
                        decod_print_signal(&g_decod_table[k], buf, r, t_rx);
                    }
                }
            }

            i = j;
            vTaskDelay(pdMS_TO_TICKS(DECOD_DID_GAP_MS));
        }

        // Se a volta inteira passou sem nenhum pedido - todos os DIDs pulados
        // por !enabled, por MODO SOLO ou por estarem mudos - nao houve nenhuma
        // chamada bloqueante e o while(1) vira CPU pura. vTaskDelay(0) NAO
        // bloqueia (so cede para tarefas de mesma prioridade), e como decod_task
        // roda em prioridade 6 e a IDLE em 0, a IDLE nunca rodava: era isso que
        // disparava o task_wdt em IDLE0 a cada 5 s.
        if (algum_pedido) {
            vTaskDelay(pdMS_TO_TICKS(DECOD_CYCLE_GAP_MS));
        } else {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}

void decod_logger_start(void)
{
    xTaskCreate(decod_task, "decod_dme", 6144, (void *)(intptr_t)MASCARA_DME, 6, NULL);
    xTaskCreate(decod_task, "decod_abs", 6144, (void *)(intptr_t)MASCARA_OUTRAS, 6, NULL);
}

// ============================================================================
//  MODO PASSIVO - decodifica as respostas que a ECU da ao OBDLink LX
// ============================================================================
//  Nao transmite NADA no barramento. Escuta os frames de resposta da ECU
//  (0x612 DME / 0x629 ABS / 0x660 KOMBI), remonta o ISO-TP na marra (SF/FF/CF,
//  sem mandar Flow Control - quem manda o FC e o OBDLink) e, quando o payload
//  fecha, procura o DID em g_decod_table[] e aplica as mesmas equacoes do modo
//  ativo.
//
//  Motivo de existir: duas ferramentas UDS no mesmo barramento se atropelam.
//  O OBDLink faz o request, o ESP32 so escuta - zero colisao.
//
//  Formato BMW Extended 11-bit na RESPOSTA (ver isotp.h):
//     byte 0 = endereco de destino = 0xF1 (tester)
//     byte 1 = PCI
//        0x0L        SF  -> L bytes de dados em [2..]
//        0x1H + LL   FF  -> total ((H)<<8)|LL, 5 bytes de dados em [3..]
//        0x2N        CF  -> sequencia N, 6 bytes de dados em [2..]
//     A resposta positiva de ReadDataByIdentifier fica: 62 DIDh DIDl <dados>
// ============================================================================

#define PASSIVE_QUEUE_DEPTH   256
#define PASSIVE_MAX_ECUS      8      // slots de remontagem, alocados sob demanda
#define PASSIVE_ASM_TIMEOUT_MS 1000

// Loga em hex os DIDs que aparecem no barramento mas nao estao na tabela
// (ou estao com todos os sinais enabled=0). Util para descobrir o que o
// OBDLink pede que voce ainda nao mapeou. Ponha 0 para silenciar.
#define PASSIVE_LOG_UNKNOWN   1

typedef struct {
    uint32_t resp_id;              // CAN ID de resposta desta ECU
    char     nome[8];
    uint8_t  buf[ISOTP_MAX_PAYLOAD];
    size_t   expected;             // tamanho total anunciado no FF
    size_t   got;                  // quanto ja foi copiado
    uint8_t  next_seq;             // proxima sequencia CF esperada
    bool     active;               // remontagem multi-frame em andamento
    uint32_t t_start_ms;
} passive_asm_t;

// ----------------------------------------------------------------------------
//  Payload UDS completo em maos: se for resposta positiva de 0x22, decodifica.
// ----------------------------------------------------------------------------
static void passive_dispatch(const passive_asm_t *a, const uint8_t *pl, size_t len,
                             uint32_t t_ms)
{
    if (len < 3) return;

    if (pl[0] == 0x7F) {                       // resposta negativa
        if (len >= 3) {
            ESP_LOGD(TAG, "[%s] NRC 0x%02X (SID 0x%02X)", a->nome, pl[2], pl[1]);
        }
        return;
    }
    if (pl[0] != 0x62) return;                 // so ReadDataByIdentifier

    uint16_t did = ((uint16_t)pl[1] << 8) | pl[2];
    const uint8_t *data = &pl[3];
    int data_len = (int)len - 3;

    // Tres situacoes distintas, que ANTES eram confundidas:
    //   na_tabela=false                  -> DID desconhecido
    //   na_tabela=true, algum_enabled    -> decodifica normalmente
    //   na_tabela=true, nenhum enabled   -> a ECU RESPONDEU mas ficava tudo
    //                                       em silencio. Era o caso do ABS e
    //                                       do painel (todos os 0xE0xx/0xE1xx
    //                                       nascem com enabled=0), e dava a
    //                                       impressao de que os dados "nao
    //                                       estavam vindo".
    bool na_tabela = false;
    bool algum     = false;
    for (size_t k = 0; k < N_SIGNALS; k++) {
        if (g_decod_table[k].did != did) continue;
        na_tabela = true;
        if (!g_en[k]) continue;
        if (!algum) {
            ESP_LOGI(TAG, "[%s] DID 0x%04X (%d B) - %s",
                     a->nome, did, data_len, g_decod_table[k].tabela);
        }
        algum = true;
        decod_print_signal_ecu(&g_decod_table[k], data, data_len, a->nome, t_ms);
    }

#if PASSIVE_LOG_UNKNOWN
    if (na_tabela && !algum) {
        // Acha o nome da tabela para o aviso ser acionavel
        const char *tab = "?";
        for (size_t k = 0; k < N_SIGNALS; k++)
            if (g_decod_table[k].did == did) { tab = g_decod_table[k].tabela; break; }
        ESP_LOGW(TAG, "[%s] DID 0x%04X (%s) RESPONDEU mas todos os sinais estao "
                      "enabled=0 - habilite em g_decod_table[]", a->nome, did, tab);
    }
    if (!na_tabela) {
        char hex[49] = {0};
        int pos = 0;
        for (int i = 0; i < data_len && pos < (int)sizeof(hex) - 4; i++) {
            pos += snprintf(&hex[pos], sizeof(hex) - pos, "%02X ", data[i]);
        }
        ESP_LOGI(TAG, "[%s] DID 0x%04X NAO MAPEADO (%d B): %s",
                 a->nome, did, data_len, hex);
    }
#endif
}

// ----------------------------------------------------------------------------
//  Alimenta o remontador com um frame de resposta desta ECU.
// ----------------------------------------------------------------------------
static void passive_feed(passive_asm_t *a, const twai_message_t *m, uint32_t now)
{
    const uint8_t *d = m->data;
    int dlc = m->data_length_code;

    if (dlc < 2)     return;
    if (d[0] != BMW_TESTER_ADDR) return;   // resposta nao e para o tester

    uint8_t pci = d[1] & 0xF0;

    // Remontagem parada no meio ha tempo demais: descarta
    if (a->active && (now - a->t_start_ms) > PASSIVE_ASM_TIMEOUT_MS) {
        ESP_LOGW(TAG, "[%s] remontagem abandonada (%u/%u B)",
                 a->nome, (unsigned)a->got, (unsigned)a->expected);
        a->active = false;
    }

    switch (pci) {
    case 0x00: {                                    // Single Frame
        size_t len = d[1] & 0x0F;
        if (len == 0 || (int)len > dlc - 2) return;
        a->active = false;
        passive_dispatch(a, &d[2], len, now);
        break;
    }
    case 0x10: {                                    // First Frame
        if (dlc < 3) return;
        size_t total = (((size_t)(d[1] & 0x0F)) << 8) | d[2];
        // BMW Extended 11-bit: o byte 0 e o endereco, entao o Single Frame so
        // carrega 6 bytes de dados. Um payload de 7 bytes JA precisa de FF -
        // o minimo legitimo aqui e 7, nao 8 (que seria o certo no ISO-TP
        // padrao, onde o SF leva 7 bytes). Com 8 aqui, toda resposta de 7 B
        // era descartada como "tamanho invalido".
        if (total < 7 || total > ISOTP_MAX_PAYLOAD) {
            ESP_LOGW(TAG, "[%s] FF com tamanho invalido (%u B)", a->nome, (unsigned)total);
            return;
        }
        int n = dlc - 3;                            // 5 bytes num frame cheio
        if (n <= 0) return;
        memcpy(a->buf, &d[3], n);
        a->expected   = total;
        a->got        = n;
        a->next_seq   = 1;
        a->active     = true;
        a->t_start_ms = now;
        break;
    }
    case 0x20: {                                    // Consecutive Frame
        if (!a->active) return;                     // CF orfao (perdemos o FF)
        uint8_t seq = d[1] & 0x0F;
        if (seq != a->next_seq) {
            ESP_LOGW(TAG, "[%s] CF fora de ordem (esperava %u, veio %u) - descartando",
                     a->nome, a->next_seq, seq);
            a->active = false;
            return;
        }
        int n = dlc - 2;                            // 6 bytes num frame cheio
        if (n <= 0) { a->active = false; return; }
        size_t falta = a->expected - a->got;
        if ((size_t)n > falta) n = (int)falta;
        memcpy(&a->buf[a->got], &d[2], n);
        a->got      += n;
        a->next_seq  = (a->next_seq + 1) & 0x0F;

        if (a->got >= a->expected) {
            a->active = false;
            passive_dispatch(a, a->buf, a->expected, now);
        }
        break;
    }
    default:                                        // 0x30 (FC) e outros: ignora
        break;
    }
}

// ----------------------------------------------------------------------------
//  Task do modo passivo.
// ----------------------------------------------------------------------------
// ----------------------------------------------------------------------------
//  Nome legivel a partir do CAN ID de resposta (0x600 + endereco da ECU).
// ----------------------------------------------------------------------------
static void passive_nome_ecu(uint32_t resp_id, char *out, size_t n)
{
    switch (resp_id) {
    case BMW_RESP_ID_FROM(BMW_DME_ADDR):   snprintf(out, n, "DME");   break;
    case BMW_RESP_ID_FROM(BMW_ABS_ADDR):   snprintf(out, n, "ABS");   break;
    case BMW_RESP_ID_FROM(BMW_KOMBI_ADDR): snprintf(out, n, "KOMBI"); break;
    default:                               snprintf(out, n, "%03lX", (unsigned long)resp_id); break;
    }
}

// ----------------------------------------------------------------------------
//  Task do modo passivo.
//
//  NAO usa lista fixa de ECUs: qualquer CAN ID na faixa 0x600-0x6FF cujo
//  payload comece com 0xF1 (destino = tester) e uma resposta de ECU e ganha
//  um slot de remontagem na hora. Assim, se o MotoScan falar com um modulo
//  em endereco diferente do esperado (o ABS desta moto e ATE, nao Bosch), ele
//  aparece no log em vez de ser descartado em silencio.
// ----------------------------------------------------------------------------
static void decod_passive_task(void *arg)
{
    QueueHandle_t q = twai_subscribe(PASSIVE_QUEUE_DEPTH);
    if (!q) {
        ESP_LOGE(TAG, "twai_subscribe falhou - modo passivo abortado");
        vTaskDelete(NULL);
        return;
    }

    static passive_asm_t ecus[PASSIVE_MAX_ECUS];
    int n_ecus = 0;

    size_t n_enabled = 0;
    for (size_t i = 0; i < N_SIGNALS; i++) if (g_en[i]) n_enabled++;

    ESP_LOGI(TAG, "============================================================");
    ESP_LOGI(TAG, "  decod_logger PASSIVO - escutando o tester (OBDLink LX)");
    ESP_LOGI(TAG, "  %u sinais na tabela, %u habilitados", (unsigned)N_SIGNALS, (unsigned)n_enabled);
    ESP_LOGI(TAG, "  Aceita QUALQUER ECU em 0x600-0x6FF que responda ao tester");
    ESP_LOGI(TAG, "  ESP32 NAO transmite neste modo - peca os dados no OBDLink");
    ESP_LOGI(TAG, "============================================================");

    can_frame_ts_t f;
    while (1) {
        if (xQueueReceive(q, &f, pdMS_TO_TICKS(100)) != pdTRUE) continue;
        if (f.msg.extd || f.msg.rtr) continue;

        uint32_t id = f.msg.identifier;
        if (id < 0x600 || id > 0x6FF)               continue;  // fora da faixa BMW ext
        if (id == BMW_REQ_ID)                       continue;  // 0x6F1 = o tester falando
        if (f.msg.data_length_code < 2)             continue;
        if (f.msg.data[0] != BMW_TESTER_ADDR)       continue;  // nao e resposta ao tester

        // Procura o slot desta ECU; cria se for a primeira vez que aparece.
        int slot = -1;
        for (int i = 0; i < n_ecus; i++) {
            if (ecus[i].resp_id == id) { slot = i; break; }
        }
        if (slot < 0) {
            if (n_ecus >= PASSIVE_MAX_ECUS) {
                ESP_LOGW(TAG, "mais de %d ECUs no barramento - 0x%03lX ignorada",
                         PASSIVE_MAX_ECUS, (unsigned long)id);
                continue;
            }
            slot = n_ecus++;
            memset(&ecus[slot], 0, sizeof(ecus[slot]));
            ecus[slot].resp_id = id;
            passive_nome_ecu(id, ecus[slot].nome, sizeof(ecus[slot].nome));
            ESP_LOGI(TAG, ">>> ECU descoberta no barramento: 0x%03lX (%s)",
                     (unsigned long)id, ecus[slot].nome);
        }

        uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
        passive_feed(&ecus[slot], &f.msg, now);
    }
}

void decod_logger_start_passive(void)
{
    decod_en_init();
    xTaskCreate(decod_passive_task, "decod_pass", 6144, NULL, 6, NULL);
}

// Desliga todos os DIDs (usado pelo "#CFG" do app antes de ligar a lista enviada).
void decod_disable_all(void)
{
    decod_en_init();
    for (size_t i = 0; i < N_SIGNALS; i++) g_en[i] = 0;
}
