// ===========================================================================
//  map_channel.c - leitura do sensor MAP GM/Delphi (Corsa 1.0 e 1.6 MPFI)
// ===========================================================================
//  ESTE ARQUIVO SO LE O MAP. Nao toca no CAN, nao toca no canal do bico.
//  E o modo de bancada: liga, imprime tensao e pressao, e pronto.
//
//  CADEIA DE MEDIDA  (rede com offset, ver secao REDE DE ENTRADA abaixo)
//      MAP pino B (0,5 a 4,9 V)
//        -> 10k ate o no; 36k do no para o +5 V; 4k7+1k8 = 6k45 do no ao GND
//        -> V_no = 0,3536 * V_sensor + 0,0982 * V_5V
//        -> GPIO35 (ADC1_CH7), atenuacao de 12 dB, faixa util ate ~2,45 V
//      0,3 V no sensor dao 0,597 V no pino; 4,9 V dao 2,224 V. Cabe inteiro.
//
//  POR QUE O CANAL DE REFERENCIA (GPIO32)
//      O MAP e RATIOMETRICO: a saida e proporcional a alimentacao. Se o
//      regulador cair de 5,00 para 4,90 V, a tensao do sensor cai 2% sem
//      que a pressao tenha mudado. Medindo o proprio 5 V por um divisor
//      igual e usando a RAZAO entre os dois canais, esse erro se cancela.
//      Com MAP_USA_REF 0 o codigo assume VS = MAP_VS_FIXO.
//
//  CONVERSAO PARA PRESSAO
//      Equacao tipica do MAP GM de 1 bar, com r = V_sensor / V_5V:
//          P [kPa] = ( r + 0,1518 ) / 0,01059
//      A tabela de teste do Corsa (apostila do Multec IEFI-6) da, por ajuste
//      linear dos pontos de 0 a 500 mmHg de vacuo:
//          P [kPa] = ( V_sensor + 1,22 ) / 0,0564
//      As duas concordam no extremo atmosferico (4,6 V -> 101 kPa) e divergem
//      ate 13 kPa no meio da faixa, porque a tabela e de tolerancia de
//      oficina. Por isso existe a calibracao de dois pontos abaixo: e ela
//      que vale depois de medida.
// ===========================================================================
#include <stdio.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "isotp.h"
#include "uds_client.h"
#include "map_channel.h"

static const char *TAG = "MAP";

// ---------------------------------------------------------------------------
//  AJUSTES
// ---------------------------------------------------------------------------
#define MAP_HZ          10      // linhas por segundo no terminal
#define MAP_JANELA_MS   200     // largura da janela de medida (ver nota abaixo)
#define MAP_PASSO_US    500     // intervalo entre amostras dentro da janela
// ---------------------------------------------------------------------------
//  POR QUE JANELA, E NAO UMA FOTO  (corrigido em 24/09)
//  A pressao no coletor de um monocilindro PULSA: cada admissao puxa o
//  coletor para baixo e ele se recupera depois. A 1400 rpm isso e uma
//  admissao a cada 86 ms (11,7 Hz); a 6000 rpm, a cada 20 ms (50 Hz).
//  A versao anterior lia 64 amostras em ~2,5 ms e repetia a cada 100 ms:
//  fotografava 3% do ciclo e mostrava ora o pico, ora o vale. Dai as linhas
//  pulando entre 60 e 107 kPa sem o motor mudar de regime. Nao era ruido:
//  era aliasing, o mesmo problema do canal do bico.
//  Agora cada linha varre uma JANELA de 200 ms, que contem pelo menos duas
//  admissoes em qualquer rotacao, e reporta media, minimo e maximo. A media
//  e o que entra em modelo de carga do motor; a diferenca entre maximo e
//  minimo e a propria pulsacao, que tambem e informacao util.
// ---------------------------------------------------------------------------
#define MAP_CSV         1       // 0 = texto legivel.  1 = linha "$M,..." p/ o visor_map.py

// ---------------------------------------------------------------------------
//  ROTACAO POR UDS  (24/09)
//  Cada janela de MAP termina com um request UDS na DME pedindo o DID 0x6203
//  (STAT_DREHZAHL_MOTOR_WERT, 2 bytes, escala 1/4). O par pressao/rotacao sai
//  na MESMA linha, com o mesmo carimbo de tempo: e isso que "sincronizado"
//  significa aqui. A defasagem entre os dois e o tempo do round-trip UDS,
//  ~35 ms, que o codigo mede e imprime na coluna rtt.
//
//  ATENCAO: com MAP_COM_RPM 1 o ESP32 TRANSMITE no barramento de diagnostico.
//  Desconecte o OBDLink LX: dois testers pedindo UDS ao mesmo tempo colidem.
//  No main.c isso exige ENABLE_CAN 1 e ENABLE_MAP_RPM 1 (sobe o TWAI em modo
//  normal em vez de LISTEN_ONLY).
// ---------------------------------------------------------------------------
#define MAP_COM_RPM     1

// A rotacao vem do DID 0x6403 da DME (req 0x6F1 / resp 0x612), campo
// STAT_DREHZAHL_MOTOR_WERT, 2 bytes, escala 1/4.
//
// NAO e o 0x6203. O historico do proprio projeto mostra isso:
//   Log_015 e Log_016 (01/09): "DID 0x6203: sem resposta (r=-49)" - r=-49 e
//     justamente o NRC 0x31, requestOutOfRange. Nunca respondeu.
//   Log_012 (25/08): "0x6403 Rotacao motor = 1505.5 / 1861.5 / 2029.5 ..."
//     com o motor girando, e 0.0000 com o motor parado.
// Mantive a varredura por seguranca, mas na ordem certa: 0x6403 primeiro.
// (a fonte da rotacao e escolhida em tempo de execucao: ver escolhe_fonte)

#define MAP_USA_REF     0       // 1 = mede o 5 V no GPIO32 (divisor proprio no pino C)
                                // 0 = assume MAP_VS_FIXO. E o caso agora: o GPIO32
                                //     esta na derivacao do MESMO divisor, que nao
                                //     serve de referencia.
                                // 0 = assume MAP_VS_FIXO
#define MAP_VS_FIXO     5.00f

// ---------------------------------------------------------------------------
//  REDE DE ENTRADA  (mudou em 24/09)
//  O divisor puro 10k / 6,5k levava o fundo de escala para baixo do piso do
//  ADC: com o motor em alta rotacao e borboleta fechada o coletor chega a
//  ~20 kPa, o sensor cai para ~0,30 V e o pino ficava em 0,118 V. O ADC do
//  ESP32 com 12 dB nao le abaixo de ~0,15 V: a linha saia com raw = 0.
//  Solucao com UM resistor do no do ADC para o +5 V: ele soma um degrau e
//  aperta um pouco o ganho.  MONTADO: 36,6 kOhm.
//        V_adc = K_DIV * V_sensor + K_OFF * V_5V
//        0,30 V -> 0,593 V    4,90 V -> 2,229 V    (tudo dentro da janela)
//  (com 82 kOhm seria 0,342 a 2,071 V, um pouco mais de span; 36,6 k perde
//   5% de resolucao e sobe mais o piso, mas cabe igual.)
//  O offset vem do MESMO 5 V do sensor, entao a medida continua ratiometrica.
//
//  Rede:  sensor --[10k]--+--[36k]-- +5 V
//                         |
//                         +-- GPIO35
//                         |
//                      [4k7 + 1k8 = 6k45] -- GND
//
//  MEDIR e corrigir: com o sensor em dois pontos de pressao, anote V_pinoB e
//  V_GPIO35. Duas equacoes, duas incognitas, saem K_DIV e K_OFF reais.
// ---------------------------------------------------------------------------
// RESISTORES MEDIDOS no multimetro (20/10): 10k0 / 36k0 / 6k45.
// Por superposicao no no:  K = (1/R_do_ramo) / (1/10k + 1/36k + 1/6k45)
//   1/10000 = 1,0000e-4   1/36000 = 2,7778e-5   1/6450 = 1,5504e-4
//   soma    = 2,8282e-4
// Os valores antigos (0,3557 / 0,0972) vinham do nominal 36,6k / 6,5k e
// erravam +0,6% e -1,0%, o que dava ~0,25 kPa de desvio na escala.
#define K_DIV           0.3536f // = 1,0000e-4 / 2,8282e-4
#define K_OFF           0.0982f // = 2,7778e-5 / 2,8282e-4  (0,491 V com 5,00 V)
#define K_DIV_REF       0.3921f // divisor puro do canal de referencia: 6450/16450

// ASSINATURAS DE DEFEITO desta rede, com 5,00 V. Servem para nao confundir
// falha de fiacao com leitura boa, que foi o que aconteceu em 20/10:
//   pino B ABERTO (fio, 10k, solda, ou sensor sem alimentacao: saida em
//   alta impedancia da no mesmo):
//       V_no = 5 * 6450/(36000+6450) = 0,760 V  ->  ~29 kPa
//   pino B em CURTO com o GND:
//       V_no = K_OFF * 5 = 0,491 V              ->  ~14 kPa
//   sensor vivo em atmosfera (4,6 V):
//       V_no = 0,3536*4,6 + 0,491 = 2,118 V     ->  ~101 kPa

// Equacao pressao x tensao.
//   0 = GM 1 bar (ratiometrica):     P = (r + B) / A,  r = V_sensor / V_5V
//   1 = tabela do Corsa (absoluta):  P = (V_sensor + B) / A
//   2 = calibracao de dois pontos (preencher MAP_CAL_* abaixo)
#define MAP_EQ          0

#define MAP_GM_A        0.01059f
#define MAP_GM_B        0.1518f
#define MAP_TAB_A       0.0564f
#define MAP_TAB_B       1.22f

// Calibracao de dois pontos (MAP_EQ 2). Meca V_sensor em duas pressoes
// conhecidas: atmosfera local (~101 kPa, motor parado) e um ponto com bomba
// de vacuo (ex.: 400 mmHg = 53,3 kPa de depressao -> 48 kPa absolutos).
#define MAP_CAL_P1      101.3f
#define MAP_CAL_V1      4.600f
#define MAP_CAL_P2      48.0f
#define MAP_CAL_V2      1.600f

// ---------------------------------------------------------------------------
//  ADC
// ---------------------------------------------------------------------------
#define MAP_UNIT        ADC_UNIT_1
#define MAP_CH_SINAL    ADC_CHANNEL_7      // GPIO35
#define MAP_CH_REF      ADC_CHANNEL_4      // GPIO32
#define MAP_ATTEN       ADC_ATTEN_DB_12    // faixa util ~150 a 2450 mV
#define MAP_BITS        ADC_BITWIDTH_12

static adc_oneshot_unit_handle_t s_adc  = NULL;
static adc_cali_handle_t         s_cali = NULL;
static bool                      s_cali_ok = false;

// A referencia do ADC do ESP32 nao e o rail de 3,3 V, e um bandgap que varia
// de chip para chip. A curva de fabrica gravada no eFuse corrige isso; sem
// ela o erro passa de 5%.
static void cali_init(void)
{
    adc_cali_line_fitting_config_t cfg = {
        .unit_id = MAP_UNIT, .atten = MAP_ATTEN, .bitwidth = MAP_BITS,
    };
    if (adc_cali_create_scheme_line_fitting(&cfg, &s_cali) == ESP_OK) {
        s_cali_ok = true;
        ESP_LOGI(TAG, "calibracao de fabrica do ADC em uso");
    } else {
        ESP_LOGW(TAG, "sem calibracao de fabrica - usando 3,3 V / 4095 (pior exatidao)");
    }
}

static inline float raw_para_volts(int raw)
{
    if (s_cali_ok) {
        int mv = 0;
        if (adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) return mv / 1000.0f;
    }
    return raw * 3.3f / 4095.0f;
}

// Varre uma janela de MAP_JANELA_MS colhendo uma amostra a cada MAP_PASSO_US.
// Devolve a media em volts e, quando pedido, o minimo e o maximo da janela.
static float le_janela(adc_channel_t ch, int ms, int *raw_med, int *raw_min, int *raw_max)
{
    const int n = (ms * 1000) / MAP_PASSO_US;
    long soma = 0; int mn = 4095, mx = 0;
    for (int i = 0; i < n; i++) {
        int r = 0;
        adc_oneshot_read(s_adc, ch, &r);
        soma += r;
        if (r < mn) mn = r;
        if (r > mx) mx = r;
        esp_rom_delay_us(MAP_PASSO_US);
    }
    int m = (int)(soma / n);
    if (raw_med) *raw_med = m;
    if (raw_min) *raw_min = mn;
    if (raw_max) *raw_max = mx;
    return raw_para_volts(m);
}

// ---------------------------------------------------------------------------
//  Conversao
// ---------------------------------------------------------------------------
static float pressao_kpa(float v_sensor, float v_5v)
{
#if   MAP_EQ == 0
    float r = (v_5v > 0.1f) ? (v_sensor / v_5v) : 0.0f;
    return (r + MAP_GM_B) / MAP_GM_A;
#elif MAP_EQ == 1
    (void)v_5v;
    return (v_sensor + MAP_TAB_B) / MAP_TAB_A;
#else
    (void)v_5v;
    const float a = (MAP_CAL_P2 - MAP_CAL_P1) / (MAP_CAL_V2 - MAP_CAL_V1);
    return MAP_CAL_P1 + a * (v_sensor - MAP_CAL_V1);
#endif
}



// ---------------------------------------------------------------------------
//  Task
// ---------------------------------------------------------------------------
#if MAP_COM_RPM
static isotp_link_t s_dme;

// Le a rotacao pela DME. Devolve rpm, ou -1 se a ECU nao respondeu.
// rtt_us recebe o tempo do round-trip, que e a defasagem real entre a
// pressao da janela e a rotacao impressa ao lado dela.
static uint32_t s_falhas = 0;      // falhas seguidas, para o diagnostico
static bool     s_sessao_ok = false;

// ---------------------------------------------------------------------------
//  De onde tirar a rotacao: a DME respondeu NRC 0x31 (requestOutOfRange) ao
//  DID 0x6203, ou seja, esse identificador nao existe nesta sessao/endereco.
//  Em vez de chutar, o codigo TESTA as tres fontes conhecidas e fica com a
//  primeira que responder. O resultado sai no log, uma vez.
// ---------------------------------------------------------------------------
typedef enum { FONTE_NENHUMA = 0, FONTE_DID_6203, FONTE_DID_6403, FONTE_OBD2 } fonte_t;
static fonte_t s_fonte = FONTE_NENHUMA;
static isotp_link_t s_obd;

static const char *fonte_nome(fonte_t f)
{
    switch (f) {
        case FONTE_DID_6203: return "UDS DME DID 0x6203";
        case FONTE_DID_6403: return "UDS DME DID 0x6403";
        case FONTE_OBD2:     return "OBD-II modo 01 PID 0C";
        default:             return "nenhuma";
    }
}

// Tenta uma fonte. Devolve rpm >= 0 se deu certo, senao <0 (codigo de erro).
static float tenta(fonte_t f, int *err, int64_t *rtt_us)
{
    uint8_t buf[32];
    int64_t t0 = esp_timer_get_time();
    int r = -1;

    if (f == FONTE_DID_6203 || f == FONTE_DID_6403) {
        uint16_t did = (f == FONTE_DID_6203) ? 0x6203 : 0x6403;
        r = uds_read_did(&s_dme, did, buf, sizeof(buf));
        if (rtt_us) *rtt_us = esp_timer_get_time() - t0;
        if (err) *err = r;
        if (r >= 2) return (((uint16_t)buf[0] << 8) | buf[1]) / 4.0f;
        return -1.0f;
    }

    // OBD-II: 01 0C -> 41 0C A B, rpm = ((A<<8)|B)/4
    const uint8_t req[2] = { 0x01, 0x0C };
    if (isotp_send(&s_obd, req, sizeof(req)) >= 0)
        r = isotp_recv(&s_obd, buf, sizeof(buf), 300);
    if (rtt_us) *rtt_us = esp_timer_get_time() - t0;
    if (err) *err = r;
    if (r >= 4 && buf[0] == 0x41 && buf[1] == 0x0C)
        return (((uint16_t)buf[2] << 8) | buf[3]) / 4.0f;
    return -1.0f;
}

static const char *erro_txt(int r, char *tmp, size_t n)
{
    if (r == ISOTP_ERR_TIMEOUT) return "timeout (sem resposta)";
    if (r <= -0x10 && r >= -0xFF) {
        snprintf(tmp, n, "NRC 0x%02X%s", (unsigned)(-r),
                 (-r == 0x31) ? " (requestOutOfRange: DID nao existe aqui)" :
                 (-r == 0x22) ? " (conditionsNotCorrect)" :
                 (-r == 0x7F) ? " (servico nao suportado nesta sessao)" : "");
        return tmp;
    }
    snprintf(tmp, n, "erro %d", r); return tmp;
}

// Varre as fontes uma vez e escolhe. Tenta tambem abrir sessao estendida,
// porque alguns DIDs so aparecem nela.
static void escolhe_fonte(void)
{
    char tmp[64];
    int err = 0; int64_t rtt = 0;

    ESP_LOGW(TAG, "procurando de onde ler a rotacao...");
    for (int tentativa = 0; tentativa < 2; tentativa++) {
        if (tentativa == 1) {
            int sr = uds_session_control(&s_dme, UDS_SESSION_EXTENDED);
            ESP_LOGW(TAG, "  sessao estendida: %s", sr == 0 ? "aceita" : "recusada");
            s_sessao_ok = (sr == 0);
            if (!s_sessao_ok) break;
        }
        static const fonte_t ordem[] = { FONTE_DID_6403, FONTE_DID_6203, FONTE_OBD2 };
        for (size_t i = 0; i < sizeof(ordem) / sizeof(ordem[0]); i++) {
            fonte_t f = ordem[i];
            float rpm = tenta(f, &err, &rtt);
            if (rpm >= 0) {
                s_fonte = f;
                ESP_LOGW(TAG, "  %s -> OK, %.0f rpm (%.0f ms)%s",
                         fonte_nome(f), rpm, rtt / 1000.0,
                         (tentativa == 1) ? " [sessao estendida]" : "");
                return;
            }
            ESP_LOGW(TAG, "  %s -> %s", fonte_nome(f), erro_txt(err, tmp, sizeof(tmp)));
        }
    }
    ESP_LOGE(TAG, "nenhuma fonte de rotacao respondeu. O ESP32 esta no barramento "
                  "de DIAGNOSTICO (conector OBD) e o OBDLink esta desconectado?");
}

static float le_rpm(int64_t *rtt_us)
{
    int err = 0;
    if (s_fonte == FONTE_NENHUMA) {
        escolhe_fonte();
        if (s_fonte == FONTE_NENHUMA) { if (rtt_us) *rtt_us = 0; return -1.0f; }
    }
    float rpm = tenta(s_fonte, &err, rtt_us);
    if (rpm >= 0) { s_falhas = 0; return rpm; }

    s_falhas++;
    if (s_falhas == 1 || (s_falhas % 50) == 0) {
        char tmp[64];
        ESP_LOGW(TAG, "rpm (%s): %s - %lu falhas seguidas",
                 fonte_nome(s_fonte), erro_txt(err, tmp, sizeof(tmp)),
                 (unsigned long)s_falhas);
    }
    if (s_falhas >= 100) {            // a fonte parou de valer: procura de novo
        s_fonte = FONTE_NENHUMA; s_falhas = 0;
    }
    return -1.0f;
}
#endif  // MAP_COM_RPM

static void map_task(void *arg)
{
    (void)arg;

    adc_oneshot_unit_init_cfg_t ucfg = { .unit_id = MAP_UNIT };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&ucfg, &s_adc));
    adc_oneshot_chan_cfg_t ccfg = { .atten = MAP_ATTEN, .bitwidth = MAP_BITS };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc, MAP_CH_SINAL, &ccfg));
#if MAP_USA_REF
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc, MAP_CH_REF, &ccfg));
#endif
    cali_init();
#if MAP_COM_RPM
    isotp_init_subscribe();
    isotp_init_dme(&s_dme);
    isotp_init_obd2_phys(&s_obd);
    ESP_LOGW(TAG, "rotacao por UDS (o ESP32 TRANSMITE no barramento de diagnostico)");
#endif

    ESP_LOGW(TAG, "=========================================================");
    ESP_LOGW(TAG, "CANAL DO MAP - modo de teste (so leitura, nada mais roda)");
    ESP_LOGW(TAG, "  sinal : GPIO35 (ADC1_CH7), ganho %.4f, offset %.4f x V5", K_DIV, K_OFF);
#if MAP_USA_REF
    ESP_LOGW(TAG, "  ref 5V: GPIO32 (ADC1_CH4), divisor K = %.4f", K_DIV_REF);
#else
    ESP_LOGW(TAG, "  ref 5V: fixa em %.2f V (sem canal de referencia)", MAP_VS_FIXO);
#endif
    ESP_LOGW(TAG, "  equacao %d  |  janela de %d ms (%d amostras)  |  %d linhas/s",
             MAP_EQ, MAP_JANELA_MS, (MAP_JANELA_MS * 1000) / MAP_PASSO_US, MAP_HZ);
    ESP_LOGW(TAG, "  esperado: ~2,12 V no pino em pressao atmosferica (101 kPa)");
    ESP_LOGW(TAG, "=========================================================");

#if !MAP_CSV
    printf("\n   raw   V_pino   V_sensor    V_5V    P_media   P_min   P_max   pulso     rpm   rtt\n");
    printf("                                        (kPa abs, na janela)        (kPa)           (ms)\n");
#endif

    const int pausa_ms = (1000 / MAP_HZ) - MAP_JANELA_MS;
    while (1) {
        int raw = 0, raw_min = 0, raw_max = 0;
        float v_pino = le_janela(MAP_CH_SINAL, MAP_JANELA_MS, &raw, &raw_min, &raw_max);
        // desconta o degrau do resistor de offset antes de desfazer o ganho
        float v_sensor;

#if MAP_USA_REF
        float v_5v = le_janela(MAP_CH_REF, 20, NULL, NULL, NULL) / K_DIV_REF;
#else
        float v_5v = MAP_VS_FIXO;
#endif
        v_sensor = (v_pino - K_OFF * v_5v) / K_DIV;

        float rpm = -1.0f; int64_t rtt = 0;
#if MAP_COM_RPM
        rpm = le_rpm(&rtt);
#endif
        float p     = pressao_kpa(v_sensor, v_5v);
        float p_min = pressao_kpa((raw_para_volts(raw_min) - K_OFF * v_5v) / K_DIV, v_5v);
        float p_max = pressao_kpa((raw_para_volts(raw_max) - K_OFF * v_5v) / K_DIV, v_5v);

#if MAP_CSV
        printf("$M,%lld,%.4f,%.4f,%.2f,%.2f,%.2f,%.0f,%lld\n",
               (long long)esp_timer_get_time(), v_sensor, v_5v, p, p_min, p_max,
               rpm, (long long)rtt);
#else
        printf("  %4d   %6.3f    %6.3f    %5.3f   %7.1f %7.1f %7.1f %6.1f  %6.0f %5.1f%s\n",
               raw, v_pino, v_sensor, v_5v, p, p_min, p_max, p_max - p_min,
               rpm, rtt / 1000.0,
               (v_pino > 2.40f) ? "   <- SATUROU, confira a rede de entrada" :
               (v_pino < 0.40f) ? "   <- abaixo do piso do ADC: falta o resistor de offset?" : "");
#endif
        if (pausa_ms > 0) vTaskDelay(pdMS_TO_TICKS(pausa_ms));
    }
}

void map_channel_start(void)
{
    xTaskCreatePinnedToCore(map_task, "map", 4096, NULL, 5, NULL, 0);
}
