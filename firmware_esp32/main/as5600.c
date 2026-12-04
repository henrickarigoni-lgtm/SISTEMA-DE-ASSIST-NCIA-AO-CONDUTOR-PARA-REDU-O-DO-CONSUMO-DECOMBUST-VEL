/* =====================================================================
 *  as5600.c — canal de estercamento do guidao (AS5600, I2C)
 *
 *  LIGACAO (modulo AS5600 generico, 3V3):
 *
 *      AS5600                         ESP32
 *      ------                         -----
 *      VCC  ---------->   3V3   (3V3, NAO 5V: o barramento ja esta em
 *                                3V3 por causa do OLED e do GPIO)
 *      GND  ---------->   GND
 *      SDA  ---------->   GPIO21   \  MESMO barramento do SSD1306
 *      SCL  ---------->   GPIO33   /  (display_oled.c) - enderecos
 *                                     diferentes, 0x36 e 0x3C, convivem
 *      DIR  ---------->   GND   (sentido de contagem; solto = indefinido)
 *      OUT  ---------->   nao usar (saida analogica/PWM; aqui e I2C)
 *
 *  Pull-up: a maioria dos modulos AS5600 ja traz 4k7 em SDA/SCL. Com o
 *  OLED no mesmo barramento ficam dois pares de 4k7 em paralelo (~2k35),
 *  ainda dentro do aceitavel a 400 kHz. Se der NACK intermitente, tirar
 *  os resistores de UM dos modulos.
 *
 *  IMA: diametralmente magnetizado, 6x2.5 mm ou similar, centrado no eixo
 *  e a 0.5..3 mm da face do chip. Ima AXIAL (polos nas faces) NAO serve -
 *  da MD=1 com angulo que nao anda direito. Conferir sempre pelo AGC.
 *
 *  REGISTRADORES usados (AMS, AS5600 datasheet rev 1.21):
 *      0x00       ZMCO       quantas vezes ZPOS/MPOS ja foram queimados
 *      0x07/0x08  CONF       configuracao (filtro, PWM, hysterese)
 *      0x0B       STATUS     bit5 MH(forte) bit4 ML(fraco) bit3 MD(detectado)
 *      0x0C/0x0D  RAW_ANGLE  12 bits crus - o que o Lucas usou
 *      0x0E/0x0F  ANGLE      igual, porem com ZPOS/MPOS e filtro aplicados
 *      0x1A       AGC        ganho do controle automatico
 *      0x1B/0x1C  MAGNITUDE  amplitude do campo vista pelo CORDIC
 *
 *  Por que RAW_ANGLE e nao ANGLE: ANGLE respeita ZPOS/MPOS gravados na
 *  OTP. Modulo de segunda mao pode vir com isso escrito e silenciosamente
 *  limitar a faixa. RAW_ANGLE e sempre o angulo fisico inteiro; o zero do
 *  estercamento e feito em software aqui (as5600_zero).
 * ===================================================================== */

#include <math.h>
#include <string.h>
#include <inttypes.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "as5600.h"

static const char *TAG = "AS5600";

/* ---------------- configuracao ---------------- */

#define AS_I2C_PORT      I2C_NUM_0
#define AS_PIN_SDA       21          /* mesmo par do OLED (display_oled.c) */
#define AS_PIN_SCL       33
#define AS_ADDR          0x36
#define AS_HZ            100000      /* 100 kHz, NAO 400k. 21/10/2026: a 400k
                                        o barramento travou (raw=0 fixo +
                                        I2C hardware timeout). A 100 kHz o
                                        tempo de subida tolerado e 4x maior,
                                        entao fio comprido e pull-up fraco
                                        ainda passam. So subir de volta
                                        depois que o teste passar limpo. */
#define AS_TIMEOUT_MS    100

#define AS_TAXA_HZ       100         /* amostragem do canal. O JY-ME01 do
                                        Lucas morreu quando ele subiu para
                                        200 Hz; 100 Hz ja e 10x a dinamica
                                        do guidao e deixa folga na I2C que
                                        o OLED tambem usa. */
#define AS_MM_N          5           /* janela da media movel (impar) */

#define AS_LSB_DEG       (360.0f / 4096.0f)   /* 0.087890625 */

/* ---------------- registradores ---------------- */

#define REG_ZMCO         0x00
#define REG_CONF_H       0x07
#define REG_STATUS       0x0B
#define REG_RAW_ANGLE_H  0x0C
#define REG_AGC          0x1A
#define REG_MAG_H        0x1B

#define ST_MH            (1 << 5)
#define ST_ML            (1 << 4)
#define ST_MD            (1 << 3)

/* ---------------- estado ---------------- */

static i2c_master_bus_handle_t s_bus = NULL;
static i2c_master_dev_handle_t s_dev = NULL;
static bool  s_ok        = false;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static float    s_graus   = 0.0f;    /* bruto filtrado, 0..360 */
static float    s_cont    = 0.0f;    /* desenrolado, sem limite */
static float    s_zero    = 0.0f;    /* referencia de software */
static bool     s_ima_ok  = false;
static bool     s_tem_amostra = false;

/* ---------------- I2C ---------------- */

static uint32_t s_err_seguidos = 0;

static esp_err_t reg_rd(uint8_t reg, uint8_t *dst, size_t n)
{
    if (!s_dev) return ESP_ERR_INVALID_STATE;
    esp_err_t e = i2c_master_transmit_receive(s_dev, &reg, 1, dst, n,
                                              AS_TIMEOUT_MS);
    if (e == ESP_OK) { s_err_seguidos = 0; return e; }

    /* Uma falha isolada e ruido; falha em cadeia e barramento travado.
       Sem isto o teste fica imprimindo "I2C hardware timeout" para
       sempre, que foi o log de 21/10/2026. */
    if (++s_err_seguidos == 5 && s_bus) {
        ESP_LOGW(TAG, "5 falhas seguidas - resetando o barramento");
        i2c_master_bus_reset(s_bus);
    }
    return e;
}

/* Le um par de registradores big-endian e devolve os 12 bits uteis. */
static bool reg_rd12(uint8_t reg, uint16_t *val)
{
    uint8_t b[2];
    if (reg_rd(reg, b, 2) != ESP_OK) return false;
    *val = (uint16_t)(((uint16_t)b[0] << 8) | b[1]) & 0x0FFF;
    return true;
}

/* ---------------- barramento preso ----------------
   Escravo I2C que perde o sincronismo no meio de um byte segura SDA em
   zero e nao solta: o mestre nao consegue nem gerar START. Dai vem
   "I2C hardware timeout" em cadeia e leitura de 12 bits toda zero (foi
   exatamente o que apareceu em 21/10/2026). A saida e bit-bang: pulsar
   SCL ate o escravo terminar o byte que ficou pela metade e liberar SDA,
   depois um STOP manual. */
static bool linhas_livres(int *nivel_sda, int *nivel_scl)
{
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << AS_PIN_SDA) | (1ULL << AS_PIN_SCL),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
    esp_rom_delay_us(50);
    int sda = gpio_get_level(AS_PIN_SDA);
    int scl = gpio_get_level(AS_PIN_SCL);
    if (nivel_sda) *nivel_sda = sda;
    if (nivel_scl) *nivel_scl = scl;
    return sda == 1 && scl == 1;
}

static bool destrava_barramento(void)
{
    int sda, scl;
    if (linhas_livres(&sda, &scl)) return true;

    ESP_LOGW(TAG, "barramento preso (SDA=%d SCL=%d) - tentando destravar",
             sda, scl);

    gpio_set_direction(AS_PIN_SCL, GPIO_MODE_OUTPUT_OD);
    gpio_set_direction(AS_PIN_SDA, GPIO_MODE_INPUT_OUTPUT_OD);
    gpio_set_level(AS_PIN_SDA, 1);

    /* ate 9 clocks: o pior caso e o escravo estar no 1o bit de um byte */
    for (int i = 0; i < 9 && gpio_get_level(AS_PIN_SDA) == 0; i++) {
        gpio_set_level(AS_PIN_SCL, 0); esp_rom_delay_us(5);
        gpio_set_level(AS_PIN_SCL, 1); esp_rom_delay_us(5);
    }
    /* STOP manual: SDA sobe com SCL alto */
    gpio_set_level(AS_PIN_SDA, 0); esp_rom_delay_us(5);
    gpio_set_level(AS_PIN_SCL, 1); esp_rom_delay_us(5);
    gpio_set_level(AS_PIN_SDA, 1); esp_rom_delay_us(5);

    bool ok = linhas_livres(&sda, &scl);
    if (ok) {
        ESP_LOGW(TAG, "barramento liberado");
    } else {
        ESP_LOGW(TAG, "CONTINUA preso (SDA=%d SCL=%d)", sda, scl);
    }
    return ok;
}

bool as5600_init(void)
{
    if (s_ok) return true;

    /* Antes de qualquer coisa: as duas linhas tem de estar em 1 em
       repouso. Se nao estiverem, abrir o driver so gera timeout. */
    destrava_barramento();

    /* O OLED pode ter aberto a I2C0 antes (oled_init). Dois
       i2c_new_master_bus() na mesma porta falham - entao tenta pegar a
       que ja existe primeiro. Ordem de boot nao importa assim. */
    if (!s_bus) {
        if (i2c_master_get_bus_handle(AS_I2C_PORT, &s_bus) != ESP_OK || !s_bus) {
            const i2c_master_bus_config_t bus_cfg = {
                .i2c_port = AS_I2C_PORT,
                .sda_io_num = AS_PIN_SDA,
                .scl_io_num = AS_PIN_SCL,
                .clk_source = I2C_CLK_SRC_DEFAULT,
                .glitch_ignore_cnt = 7,
                .flags.enable_internal_pullup = true,
            };
            if (i2c_new_master_bus(&bus_cfg, &s_bus) != ESP_OK) {
                ESP_LOGE(TAG, "i2c_new_master_bus falhou (I2C%d ja em uso?)",
                         AS_I2C_PORT);
                s_bus = NULL;
                return false;
            }
        }
    }

    /* Sem i2c_master_probe() aqui, de proposito. 21/10/2026: a varredura
       achava 0x36 e o probe seguinte, no MESMO endereco, expirava - probe
       logo depois de uma varredura inteira deixa o barramento em estado
       ruim, e de todo jeito probe so testa o ACK do endereco, que nao
       prova que o chip responde dados. O teste de vida aqui e ler um
       registrador de verdade, com reset de barramento entre tentativas. */
    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = AS_ADDR,
        .scl_speed_hz    = AS_HZ,
    };
    if (i2c_master_bus_add_device(s_bus, &dev_cfg, &s_dev) != ESP_OK) {
        ESP_LOGE(TAG, "bus_add_device falhou");
        return false;
    }

    s_ok = true;   /* reg_rd() exige; cai para false logo abaixo se nao vier nada */

    uint8_t st = 0;
    bool vivo = false;
    for (int tent = 1; tent <= 5; tent++) {
        esp_err_t e = reg_rd(REG_STATUS, &st, 1);
        if (e == ESP_OK) { vivo = true; break; }
        ESP_LOGW(TAG, "tentativa %d/5 de ler STATUS: %s", tent, esp_err_to_name(e));
        i2c_master_bus_reset(s_bus);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (!vivo) {
        ESP_LOGE(TAG, "0x%02X deu ACK mas nao devolve registrador. "
                      "SDA=GPIO%d SCL=GPIO%d a %d kHz",
                 AS_ADDR, AS_PIN_SDA, AS_PIN_SCL, AS_HZ / 1000);
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
        s_ok  = false;
        return false;
    }
    ESP_LOGI(TAG, "STATUS=0x%02X na primeira leitura - o chip responde dados", st);

    uint8_t zmco = 0xFF, conf[2] = {0, 0};
    reg_rd(REG_ZMCO, &zmco, 1);
    reg_rd(REG_CONF_H, conf, 2);
    ESP_LOGI(TAG, "AS5600 em 0x%02X, SDA=GPIO%d SCL=GPIO%d, %d kHz",
             AS_ADDR, AS_PIN_SDA, AS_PIN_SCL, AS_HZ / 1000);
    ESP_LOGI(TAG, "ZMCO=%u (gravacoes OTP ja usadas)  CONF=0x%02X%02X",
             zmco & 0x03, conf[0], conf[1]);
    if ((zmco & 0x03) != 0)
        ESP_LOGW(TAG, "este modulo JA teve ZPOS/MPOS queimados - por isso "
                      "aqui se le RAW_ANGLE (0x0C), que ignora isso");
    return true;
}

bool as5600_status(bool *md, bool *ml, bool *mh, uint8_t *agc, uint16_t *magnitude)
{
    if (!s_ok) return false;
    uint8_t st = 0, ag = 0;
    uint16_t mg = 0;
    if (reg_rd(REG_STATUS, &st, 1) != ESP_OK) return false;
    if (reg_rd(REG_AGC, &ag, 1) != ESP_OK)    return false;
    if (!reg_rd12(REG_MAG_H, &mg))            return false;
    if (md) *md = (st & ST_MD) != 0;
    if (ml) *ml = (st & ST_ML) != 0;
    if (mh) *mh = (st & ST_MH) != 0;
    if (agc) *agc = ag;
    if (magnitude) *magnitude = mg;
    return true;
}

bool as5600_read_deg(float *graus)
{
    uint16_t raw;
    if (!s_ok || !reg_rd12(REG_RAW_ANGLE_H, &raw)) return false;
    if (graus) *graus = (float)raw * AS_LSB_DEG;
    return true;
}

void as5600_zero(void)
{
    portENTER_CRITICAL(&s_mux);
    s_zero = s_cont;
    portEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "zero do estercamento redefinido");
}

bool as5600_get(float *graus, float *delta, bool *ok_ima)
{
    bool tem;
    portENTER_CRITICAL(&s_mux);
    tem = s_tem_amostra;
    if (graus)  *graus  = s_graus;
    if (delta)  *delta  = s_cont - s_zero;
    if (ok_ima) *ok_ima = s_ima_ok;
    portEXIT_CRITICAL(&s_mux);
    return tem;
}

/* ---------------- desenrolar 0/360 ----------------
   O guidao da G 310 GS usa ~77 graus de faixa, mas nada garante que o ima
   esteja montado longe da costura do 0/360 - e se estiver em cima dela, a
   leitura crua pula de 359 para 1 no meio de uma curva. Aqui a diferenca
   entre amostras e trazida para (-180, +180] e acumulada: 360 -> 361, sem
   degrau. A 100 Hz o guidao teria de passar de 18000 graus/s para enganar
   esta regra. */
static float desenrola(float anterior, float atual)
{
    float d = atual - anterior;
    while (d >  180.0f) d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    return d;
}

/* ---------------- task do canal ---------------- */

static void as5600_task(void *arg)
{
    (void)arg;
    const TickType_t periodo = pdMS_TO_TICKS(1000 / AS_TAXA_HZ);
    TickType_t t0 = xTaskGetTickCount();

    float jan[AS_MM_N];
    int   n_jan = 0, i_jan = 0;
    float ant = 0.0f;
    bool  primeira = true;
    uint32_t falhas = 0;

    for (;;) {
        float g;
        if (as5600_read_deg(&g)) {
            /* media movel sobre o BRUTO so faz sentido longe da costura;
               por isso o filtro roda no desenrolado e o bruto exibido e o
               ultimo valor cru. Filtro igual ao do Lucas (media movel),
               que la serviu para matar o ruido de alta frequencia que
               apareceu no ensaio de 39 s. */
            float cont;
            if (primeira) { cont = g; primeira = false; }
            else          { cont = ant + desenrola(ant, g); }
            ant = cont;

            jan[i_jan] = cont;
            i_jan = (i_jan + 1) % AS_MM_N;
            if (n_jan < AS_MM_N) n_jan++;
            float soma = 0.0f;
            for (int i = 0; i < n_jan; i++) soma += jan[i];
            float filt = soma / (float)n_jan;

            bool md = false, ml = false, mh = false;
            as5600_status(&md, &ml, &mh, NULL, NULL);

            portENTER_CRITICAL(&s_mux);
            s_graus  = g;
            s_cont   = filt;
            s_ima_ok = md && !ml && !mh;
            s_tem_amostra = true;
            portEXIT_CRITICAL(&s_mux);
        } else if (++falhas % 100 == 1) {
            ESP_LOGW(TAG, "leitura I2C falhou (%" PRIu32 " no total)", falhas);
        }
        vTaskDelayUntil(&t0, periodo);
    }
}

void as5600_channel_start(void)
{
    if (!as5600_init()) {
        ESP_LOGE(TAG, "canal de estercamento NAO subiu");
        return;
    }
    xTaskCreatePinnedToCore(as5600_task, "as5600", 3072, NULL, 5, NULL, 0);
    ESP_LOGI(TAG, "canal de estercamento a %d Hz (media movel de %d)",
             AS_TAXA_HZ, AS_MM_N);
}

/* ---------------- teste de bancada ---------------- */

static void varre_barramento(void)
{
    if (!s_bus) {
        if (i2c_master_get_bus_handle(AS_I2C_PORT, &s_bus) != ESP_OK || !s_bus) {
            const i2c_master_bus_config_t bus_cfg = {
                .i2c_port = AS_I2C_PORT,
                .sda_io_num = AS_PIN_SDA,
                .scl_io_num = AS_PIN_SCL,
                .clk_source = I2C_CLK_SRC_DEFAULT,
                .glitch_ignore_cnt = 7,
                .flags.enable_internal_pullup = true,
            };
            if (i2c_new_master_bus(&bus_cfg, &s_bus) != ESP_OK) {
                ESP_LOGE(TAG, "nao consegui abrir a I2C%d", AS_I2C_PORT);
                return;
            }
        }
    }
    ESP_LOGW(TAG, "varrendo I2C%d (SDA=GPIO%d, SCL=GPIO%d)...",
             AS_I2C_PORT, AS_PIN_SDA, AS_PIN_SCL);
    int achou = 0;
    for (uint8_t a = 0x08; a < 0x78; a++) {
        esp_rom_delay_us(200);
        if (i2c_master_probe(s_bus, a, 50) == ESP_OK) {
            ESP_LOGW(TAG, "  achei 0x%02X%s", a,
                     a == AS_ADDR ? "  <- AS5600"
                   : a == 0x3C    ? "  <- SSD1306 (OLED)" : "");
            achou++;
        }
    }
    /* Varredura inteira deixa o barramento com 0x70 NACKs na conta; um
       reset aqui evita que a PROXIMA transacao pague por isso. */
    i2c_master_bus_reset(s_bus);
    vTaskDelay(pdMS_TO_TICKS(20));

    if (!achou) {
        ESP_LOGE(TAG, "barramento VAZIO. Conferir, nesta ordem:");
        ESP_LOGE(TAG, "  (a) SDA no GPIO%d e SCL no GPIO%d - trocados da"
                      " exatamente este sintoma", AS_PIN_SDA, AS_PIN_SCL);
        ESP_LOGE(TAG, "  (b) VCC do modulo em 3V3 e GND comum com o ESP32");
        ESP_LOGE(TAG, "  (c) pull-up 4k7 em SDA/SCL (quase todo modulo ja tem)");
        ESP_LOGE(TAG, "  (d) o AS5600 responde SEM ima - se nao responde,");
        ESP_LOGE(TAG, "      o problema e eletrico, nao magnetico");
    }
}

void as5600_test_run(void)
{
    ESP_LOGW(TAG, "=== TESTE DE BANCADA DO SENSOR DE ESTERCAMENTO (AS5600) ===");
    ESP_LOGW(TAG, "ligacao: VCC->3V3  GND->GND  SDA->GPIO%d  SCL->GPIO%d  DIR->GND",
             AS_PIN_SDA, AS_PIN_SCL);

    /* ---- etapa 0: as duas linhas em repouso ----
       Barata e decide tudo. Com pull-up presente e ninguem falando, SDA e
       SCL ficam em 1. Qualquer uma em 0 aqui e defeito ELETRICO: nem
       adianta olhar angulo depois. */
    ESP_LOGW(TAG, "--- etapa 0: nivel das linhas em repouso ---");
    int nsda = -1, nscl = -1;
    bool livre = linhas_livres(&nsda, &nscl);
    ESP_LOGW(TAG, "SDA(GPIO%d)=%d   SCL(GPIO%d)=%d   -> %s",
             AS_PIN_SDA, nsda, AS_PIN_SCL, nscl,
             livre ? "OK (as duas em repouso alto)" : "PROBLEMA");
    if (!livre) {
        if (!nsda && !nscl)
            ESP_LOGE(TAG, "as DUAS em zero: quase sempre GND/VCC do modulo "
                          "solto, ou SDA/SCL trocados com GND na barra");
        else if (!nsda)
            ESP_LOGE(TAG, "SDA preso em zero: escravo travado no meio de um "
                          "byte, ou curto de SDA para GND. Leitura vira 0x000 "
                          "em todo registrador - foi o log de 21/10/2026");
        else
            ESP_LOGE(TAG, "SCL preso em zero: curto para GND, ou pull-up "
                          "ausente com o pino em saida por outro driver");
        destrava_barramento();
    }

    varre_barramento();

    if (!as5600_init()) {
        ESP_LOGE(TAG, "AS5600 nao respondeu. O modulo pode estar morto - foi");
        ESP_LOGE(TAG, "assim que o encoder anterior do Lucas (JY-ME01) saiu de");
        ESP_LOGE(TAG, "cena. Sem resposta em 0x36 nao ha o que testar.");
        for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
    }

    /* ---- etapa 1: o ima ----
       Antes de olhar angulo, decidir se o conjunto sensor+ima esta sao.
       Angulo errado por ima torto parece angulo bom. */
    ESP_LOGW(TAG, "--- etapa 1: estado do ima (5 s) ---");
    for (int i = 0; i < 10; i++) {
        bool md, ml, mh; uint8_t agc; uint16_t mag;
        if (as5600_status(&md, &ml, &mh, &agc, &mag)) {
            printf("MD=%d ML=%d MH=%d  AGC=%3u  MAG=%4u   %s\n",
                   md, ml, mh, agc, mag,
                   !md ? "SEM IMA (ou longe demais)"
                   : ml ? "campo FRACO - aproximar o ima"
                   : mh ? "campo FORTE - afastar o ima"
                        : "ima OK");
        } else {
            printf("falha de leitura I2C\n");
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    ESP_LOGW(TAG, "AGC ideal fica perto do meio da escala (0..128 em 3V3).");
    ESP_LOGW(TAG, "AGC colado em 0 = ima perto demais; colado no teto = longe.");

    /* ---- etapa 2: angulo ----
       Criterio do Lucas (secao 4 do TCC dele): girar de um batente ao
       outro e a leitura acompanhar continuamente, sem descontinuidade nem
       salto abrupto, repetindo nos dois sentidos. No guidao da G 310 GS
       ele mediu 77.70 e 76.82 graus de curso total. */
    ESP_LOGW(TAG, "--- etapa 2: angulo continuo ---");
    ESP_LOGW(TAG, "gire o ima/guidao DEVAGAR de um batente ao outro e volte.");
    ESP_LOGW(TAG, "esperado: 'cont' varia sem pulo; no guidao, ~77 graus de curso.");

    float ant = 0.0f, cont = 0.0f, mn = 1e9f, mx = -1e9f;
    bool primeira = true;
    uint32_t saltos = 0, n = 0, zeros = 0;
    const float LIM_SALTO = 30.0f;   /* 10 Hz: 30 graus entre amostras =
                                        300 graus/s. Guidao humano nao faz
                                        isso; se aparecer, e o sensor. */
    for (;;) {
        float g;
        if (!as5600_read_deg(&g)) {
            printf("falha de leitura I2C\n");
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        float d = 0.0f;
        if (primeira) { cont = g; primeira = false; }
        else {
            d = desenrola(ant, g);
            cont += d;
            if (fabsf(d) > LIM_SALTO) saltos++;
        }
        /* raw exatamente 0.0000 por muitas amostras seguidas nao e angulo:
           e SDA em zero devolvendo 0x000. Angulo real tremula no ultimo
           bit mesmo parado. */
        if (g == 0.0f) { if (++zeros == 20) ESP_LOGE(TAG,
            "20 leituras seguidas de EXATAMENTE 0.00 - isto nao e angulo, "
            "e o barramento devolvendo 0x000. Pare e confira a etapa 0."); }
        else zeros = 0;

        ant = g;
        if (cont < mn) mn = cont;
        if (cont > mx) mx = cont;
        n++;

        bool md = false, ml = false, mh = false; uint8_t agc = 0;
        as5600_status(&md, &ml, &mh, &agc, NULL);

        printf("raw=%7.2f deg  cont=%8.2f  d=%+6.2f  curso=%6.2f  "
               "min=%7.2f max=%7.2f  MD=%d AGC=%3u  saltos=%" PRIu32 "/%" PRIu32 "%s\n",
               g, cont, d, mx - mn, mn, mx, md, agc, saltos, n,
               (!md ? "  <- SEM IMA" : (ml ? "  <- FRACO" : (mh ? "  <- FORTE" : ""))));

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
