/* =====================================================================
 *  display_oled.c — OLED SSD1306 128x64 por I2C
 *  ESP-IDF v6.x · ESP32 · TCC BMW G 310 GS · Anderson Rigoni
 *
 *  Porte do display do sistema do Lucas (show_data_display() em
 *  BLUETOOTH_SEM_INTERNET_COM_DISPLAY.py / display_task() em
 *  rustfied/src/tasks.rs) para ESP-IDF, sem luma.oled, sem PIL, sem
 *  embedded-graphics e sem arquivo de fonte: fonte 5x7 embutida aqui e
 *  escalada por replicacao de pixel.
 *
 *  --- LIGACAO ----------------------------------------------------------
 *  I2C0. SDA no 21 (default de I2C do ESP32) e SCL no 33, NAO no 22:
 *  o 22 e do canal Hall (HALL_GPIO em hall_channel.c). Os outros estao
 *  tomados por TWAI (25/27), MAX6675 (14/13/26), MAP (35/32), bico
 *  (34 + gerador 23) e porta_test (18/19). O I2C do ESP32 sai em
 *  qualquer GPIO pela matriz, entao 21/33 nao custa nada.
 *
 *      SSD1306            ESP32
 *      -------            -----
 *      VCC  ---------->   3V3     (modulo de 4 pinos com regulador aceita
 *                                  3V3 ou 5V; em 3V3 o nivel do I2C ja
 *                                  casa com o GPIO e dispensa shifter)
 *      GND  ---------->   GND     (terra COMUM)
 *      SDA  ---------->   GPIO21
 *      SCL  ---------->   GPIO33
 *
 *  Pull-up: a maioria dos modulos SSD1306 ja traz 4k7 em SDA/SCL. O
 *  codigo liga tambem o pull-up interno do ESP32 (~45k), que sozinho NAO
 *  aguenta 400 kHz - se o modulo nao tiver os resistores, ponha 4k7
 *  externos para 3V3 em cada linha.
 *
 *  Endereco: 0x3C (o mesmo do sistema do Lucas). Modulo com jumper em
 *  0x3D existe - a varredura em oled_test_run() informa o que achou.
 *
 *  ATENCAO quando o AS5600 entrar: no sistema do Lucas o sensor de angulo
 *  divide ESTE barramento (display 0x3C, AS5600 0x36). Enderecos
 *  diferentes, convivem - mas use o MESMO bus handle, nao chame
 *  i2c_new_master_bus() duas vezes na I2C0.
 *
 *  --- FONTE ------------------------------------------------------------
 *  5x7 em celula de 6x8, column-major, bit 0 = linha de cima. Faixa
 *  0x20..0x7E mais um grau (0xB0 ou 0x7F) na ultima posicao.
 *  Escala 1 = 6x8 (21 colunas x 8 linhas), 2 = 12x16, 3 = 18x24.
 *
 *  --- O QUE MUDOU EM RELACAO AO CODIGO DO LUCAS ------------------------
 *  1. O lock NAO e segurado durante o desenho nem durante o flush I2C.
 *     No Python o 'with raw_data_lock' esta dentro do 'with canvas()',
 *     entao as threads de aquisicao esperam o display inteiro. Aqui o
 *     valor e copiado e o lock sai antes de desenhar.
 *  2. Nada de fill="green"/"blue": o SSD1306 e monocromatico e aquilo
 *     nao fazia nada no original.
 *  3. Campo sem dado imprime "--.--", nao um numero de lixo (no Python o
 *     display_shared_buff nasce tupla vazia e estoura IndexError
 *     silencioso nas primeiras iteracoes).
 *  4. Framebuffer completo em RAM e um unico flush de 1024 B por quadro,
 *     em vez de uma transacao por elemento desenhado.
 * ===================================================================== */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "display_oled.h"

/* ---------------- configuracao ---------------- */

#define OLED_I2C_PORT    I2C_NUM_0
#define OLED_PIN_SDA     21
#define OLED_PIN_SCL     33
#define OLED_ADDR        0x3C
#define OLED_HZ          400000
#define OLED_TIMEOUT_MS  100

/* Periodo de atualizacao do painel. O Lucas usa 100 ms no Python e
   500 ms no Rust. 200 ms (5 Hz) e o suficiente para o piloto ler e nao
   compete com a aquisicao: um flush de 1024 B a 400 kHz custa ~21 ms de
   barramento. */
#define OLED_PERIODO_MS  200

static const char *TAG = "oled";

/* ---------------- estado ---------------- */

static i2c_master_bus_handle_t s_bus = NULL;
static i2c_master_dev_handle_t s_dev = NULL;
static bool s_ok = false;
static uint8_t s_fb[OLED_W * OLED_H / 8];   /* 1024 B, 8 paginas de 128 */

/* ---------------- fonte 5x7 ---------------- */

#define FONTE_PRIM  0x20
#define FONTE_ULT   0x7E
#define FONTE_GRAU  (FONTE_ULT - FONTE_PRIM + 1)   /* indice do grau */

static const uint8_t s_fonte[][5] = {
    {0x00,0x00,0x00,0x00,0x00}, /* 0x20 espaco */
    {0x00,0x00,0x5F,0x00,0x00}, /* !  */
    {0x00,0x07,0x00,0x07,0x00}, /* "  */
    {0x14,0x7F,0x14,0x7F,0x14}, /* #  */
    {0x24,0x2A,0x7F,0x2A,0x12}, /* $  */
    {0x23,0x13,0x08,0x64,0x62}, /* %  */
    {0x36,0x49,0x55,0x22,0x50}, /* &  */
    {0x00,0x05,0x03,0x00,0x00}, /* '  */
    {0x00,0x1C,0x22,0x41,0x00}, /* (  */
    {0x00,0x41,0x22,0x1C,0x00}, /* )  */
    {0x14,0x08,0x3E,0x08,0x14}, /* *  */
    {0x08,0x08,0x3E,0x08,0x08}, /* +  */
    {0x00,0x50,0x30,0x00,0x00}, /* ,  */
    {0x08,0x08,0x08,0x08,0x08}, /* -  */
    {0x00,0x60,0x60,0x00,0x00}, /* .  */
    {0x20,0x10,0x08,0x04,0x02}, /* /  */
    {0x3E,0x51,0x49,0x45,0x3E}, /* 0  */
    {0x00,0x42,0x7F,0x40,0x00}, /* 1  */
    {0x42,0x61,0x51,0x49,0x46}, /* 2  */
    {0x21,0x41,0x45,0x4B,0x31}, /* 3  */
    {0x18,0x14,0x12,0x7F,0x10}, /* 4  */
    {0x27,0x45,0x45,0x45,0x39}, /* 5  */
    {0x3C,0x4A,0x49,0x49,0x30}, /* 6  */
    {0x01,0x71,0x09,0x05,0x03}, /* 7  */
    {0x36,0x49,0x49,0x49,0x36}, /* 8  */
    {0x06,0x49,0x49,0x29,0x1E}, /* 9  */
    {0x00,0x36,0x36,0x00,0x00}, /* :  */
    {0x00,0x56,0x36,0x00,0x00}, /* ;  */
    {0x08,0x14,0x22,0x41,0x00}, /* <  */
    {0x14,0x14,0x14,0x14,0x14}, /* =  */
    {0x00,0x41,0x22,0x14,0x08}, /* >  */
    {0x02,0x01,0x51,0x09,0x06}, /* ?  */
    {0x32,0x49,0x79,0x41,0x3E}, /* @  */
    {0x7E,0x11,0x11,0x11,0x7E}, /* A  */
    {0x7F,0x49,0x49,0x49,0x36}, /* B  */
    {0x3E,0x41,0x41,0x41,0x22}, /* C  */
    {0x7F,0x41,0x41,0x22,0x1C}, /* D  */
    {0x7F,0x49,0x49,0x49,0x41}, /* E  */
    {0x7F,0x09,0x09,0x01,0x01}, /* F  */
    {0x3E,0x41,0x41,0x51,0x32}, /* G  */
    {0x7F,0x08,0x08,0x08,0x7F}, /* H  */
    {0x00,0x41,0x7F,0x41,0x00}, /* I  */
    {0x20,0x40,0x41,0x3F,0x01}, /* J  */
    {0x7F,0x08,0x14,0x22,0x41}, /* K  */
    {0x7F,0x40,0x40,0x40,0x40}, /* L  */
    {0x7F,0x02,0x04,0x02,0x7F}, /* M  */
    {0x7F,0x04,0x08,0x10,0x7F}, /* N  */
    {0x3E,0x41,0x41,0x41,0x3E}, /* O  */
    {0x7F,0x09,0x09,0x09,0x06}, /* P  */
    {0x3E,0x41,0x51,0x21,0x5E}, /* Q  */
    {0x7F,0x09,0x19,0x29,0x46}, /* R  */
    {0x46,0x49,0x49,0x49,0x31}, /* S  */
    {0x01,0x01,0x7F,0x01,0x01}, /* T  */
    {0x3F,0x40,0x40,0x40,0x3F}, /* U  */
    {0x1F,0x20,0x40,0x20,0x1F}, /* V  */
    {0x7F,0x20,0x18,0x20,0x7F}, /* W  */
    {0x63,0x14,0x08,0x14,0x63}, /* X  */
    {0x03,0x04,0x78,0x04,0x03}, /* Y  */
    {0x61,0x51,0x49,0x45,0x43}, /* Z  */
    {0x00,0x00,0x7F,0x41,0x41}, /* [  */
    {0x02,0x04,0x08,0x10,0x20}, /* \  */
    {0x41,0x41,0x7F,0x00,0x00}, /* ]  */
    {0x04,0x02,0x01,0x02,0x04}, /* ^  */
    {0x40,0x40,0x40,0x40,0x40}, /* _  */
    {0x00,0x01,0x02,0x04,0x00}, /* `  */
    {0x20,0x54,0x54,0x54,0x78}, /* a  */
    {0x7F,0x48,0x44,0x44,0x38}, /* b  */
    {0x38,0x44,0x44,0x44,0x20}, /* c  */
    {0x38,0x44,0x44,0x48,0x7F}, /* d  */
    {0x38,0x54,0x54,0x54,0x18}, /* e  */
    {0x08,0x7E,0x09,0x01,0x02}, /* f  */
    {0x08,0x14,0x54,0x54,0x3C}, /* g  */
    {0x7F,0x08,0x04,0x04,0x78}, /* h  */
    {0x00,0x44,0x7D,0x40,0x00}, /* i  */
    {0x20,0x40,0x44,0x3D,0x00}, /* j  */
    {0x00,0x7F,0x10,0x28,0x44}, /* k  */
    {0x00,0x41,0x7F,0x40,0x00}, /* l  */
    {0x7C,0x04,0x18,0x04,0x78}, /* m  */
    {0x7C,0x08,0x04,0x04,0x78}, /* n  */
    {0x38,0x44,0x44,0x44,0x38}, /* o  */
    {0x7C,0x14,0x14,0x14,0x08}, /* p  */
    {0x08,0x14,0x14,0x18,0x7C}, /* q  */
    {0x7C,0x08,0x04,0x04,0x08}, /* r  */
    {0x48,0x54,0x54,0x54,0x20}, /* s  */
    {0x04,0x3F,0x44,0x40,0x20}, /* t  */
    {0x3C,0x40,0x40,0x20,0x5C}, /* u  */
    {0x1C,0x20,0x40,0x20,0x1C}, /* v  */
    {0x3C,0x40,0x30,0x40,0x3C}, /* w  */
    {0x44,0x28,0x10,0x28,0x44}, /* x  */
    {0x0C,0x50,0x50,0x50,0x3C}, /* y  */
    {0x44,0x64,0x54,0x4C,0x44}, /* z  */
    {0x00,0x08,0x36,0x41,0x00}, /* {  */
    {0x00,0x00,0x7F,0x00,0x00}, /* |  */
    {0x00,0x41,0x36,0x08,0x00}, /* }  */
    {0x08,0x08,0x2A,0x1C,0x08}, /* ~  */
    {0x00,0x07,0x05,0x07,0x00}, /* grau (0x7F ou 0xB0) */
};

/* ---------------- I2C ---------------- */

static bool cmd(const uint8_t *c, size_t n)
{
    if (!s_dev) return false;
    uint8_t buf[16];
    if (n + 1 > sizeof(buf)) return false;
    buf[0] = 0x00;                  /* byte de controle: comando */
    memcpy(buf + 1, c, n);
    return i2c_master_transmit(s_dev, buf, n + 1,
                               OLED_TIMEOUT_MS) == ESP_OK;
}

static bool cmd1(uint8_t c)        { return cmd(&c, 1); }
static bool cmd2(uint8_t a, uint8_t b)
{ const uint8_t v[2] = {a, b}; return cmd(v, 2); }

/* ---------------- init ---------------- */

bool oled_init(void)
{
    if (s_ok) return true;

    if (!s_bus) {
        const i2c_master_bus_config_t bus_cfg = {
            .i2c_port = OLED_I2C_PORT,
            .sda_io_num = OLED_PIN_SDA,
            .scl_io_num = OLED_PIN_SCL,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        if (i2c_new_master_bus(&bus_cfg, &s_bus) != ESP_OK) {
            ESP_LOGE(TAG, "i2c_new_master_bus falhou (I2C%d ja em uso?)",
                     OLED_I2C_PORT);
            return false;
        }
    }

    if (i2c_master_probe(s_bus, OLED_ADDR, OLED_TIMEOUT_MS) != ESP_OK) {
        ESP_LOGE(TAG, "nada responde em 0x%02X. SDA=GPIO%d SCL=GPIO%d",
                 OLED_ADDR, OLED_PIN_SDA, OLED_PIN_SCL);
        return false;
    }

    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = OLED_ADDR,
        .scl_speed_hz = OLED_HZ,
    };
    if (i2c_master_bus_add_device(s_bus, &dev_cfg, &s_dev) != ESP_OK) {
        ESP_LOGE(TAG, "bus_add_device falhou");
        return false;
    }

    /* Sequencia de init do SSD1306 (datasheet SSD1306 rev 1.1, 128x64,
       charge pump interno - o modulo nao tem fonte de 7,5 V externa). */
    bool r = true;
    r &= cmd1(0xAE);              /* display OFF durante a configuracao  */
    r &= cmd2(0xD5, 0x80);        /* clock: divisor 1, freq 8            */
    r &= cmd2(0xA8, 0x3F);        /* multiplex 64 linhas                 */
    r &= cmd2(0xD3, 0x00);        /* offset vertical 0                   */
    r &= cmd1(0x40);              /* linha de inicio 0                   */
    r &= cmd2(0x8D, 0x14);        /* charge pump LIGADO (sem isso a tela
                                     fica preta mesmo respondendo no I2C) */
    r &= cmd2(0x20, 0x00);        /* enderecamento HORIZONTAL            */
    r &= cmd1(0xA1);              /* remap de coluna (0xA0 espelha em x) */
    r &= cmd1(0xC8);              /* varredura COM decrescente (0xC0
                                     espelha em y) - 0xA1+0xC8 e a
                                     orientacao normal do modulo         */
    r &= cmd2(0xDA, 0x12);        /* pinos COM: alternado, sem remap L/R */
    r &= cmd2(0x81, 0xCF);        /* contraste                           */
    r &= cmd2(0xD9, 0xF1);        /* pre-charge                          */
    r &= cmd2(0xDB, 0x40);        /* VCOMH                               */
    r &= cmd1(0xA4);              /* mostra o conteudo da RAM            */
    r &= cmd1(0xA6);              /* nao invertido                       */
    r &= cmd1(0x2E);              /* para scroll, se estava ligado       */
    r &= cmd1(0xAF);              /* display ON                          */

    if (!r) {
        ESP_LOGE(TAG, "display respondeu ao probe mas recusou a config");
        return false;
    }

    s_ok = true;
    memset(s_fb, 0, sizeof(s_fb));
    oled_flush();
    ESP_LOGI(TAG, "SSD1306 128x64 em 0x%02X, SDA=GPIO%d SCL=GPIO%d, %d kHz",
             OLED_ADDR, OLED_PIN_SDA, OLED_PIN_SCL, OLED_HZ / 1000);
    return true;
}

/* ---------------- desenho ---------------- */

void oled_clear(void) { memset(s_fb, 0, sizeof(s_fb)); }

void oled_pixel(int x, int y, bool aceso)
{
    if (x < 0 || x >= OLED_W || y < 0 || y >= OLED_H) return;
    uint8_t *p = &s_fb[(y / 8) * OLED_W + x];
    uint8_t m = (uint8_t)(1u << (y & 7));
    if (aceso) *p |= m; else *p = (uint8_t)(*p & ~m);
}

void oled_fill_rect(int x, int y, int w, int h, bool aceso)
{
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
            oled_pixel(x + i, y + j, aceso);
}

static const uint8_t *glifo(unsigned char c)
{
    if (c == 0xB0 || c == 0x7F) return s_fonte[FONTE_GRAU];
    if (c < FONTE_PRIM || c > FONTE_ULT) c = '?';
    return s_fonte[c - FONTE_PRIM];
}

int oled_text_w(const char *s, int escala)
{
    if (escala < 1) escala = 1;
    return (int)strlen(s) * 6 * escala;
}

int oled_text(int x, int y, const char *s, int escala)
{
    if (escala < 1) escala = 1;
    for (; *s; s++) {
        const uint8_t *g = glifo((unsigned char)*s);
        for (int col = 0; col < 5; col++) {
            uint8_t bits = g[col];
            for (int lin = 0; lin < 7; lin++) {
                if (!(bits & (1u << lin))) continue;
                /* replicacao de pixel: cada ponto da fonte vira um
                   quadrado escala x escala */
                oled_fill_rect(x + col * escala, y + lin * escala,
                               escala, escala, true);
            }
        }
        x += 6 * escala;            /* 5 de glifo + 1 de espacamento */
        if (x >= OLED_W) break;
    }
    return x;
}

void oled_flush(void)
{
    if (!s_ok) return;
    /* janela = tela inteira, enderecamento horizontal */
    if (!cmd(( const uint8_t[]){0x21, 0, OLED_W - 1}, 3)) return;
    if (!cmd(( const uint8_t[]){0x22, 0, (OLED_H / 8) - 1}, 3)) return;

    static uint8_t tx[1 + sizeof(s_fb)];
    tx[0] = 0x40;                   /* byte de controle: dados */
    memcpy(tx + 1, s_fb, sizeof(s_fb));
    esp_err_t e = i2c_master_transmit(s_dev, tx, sizeof(tx), OLED_TIMEOUT_MS);
    if (e != ESP_OK) ESP_LOGW(TAG, "flush falhou: %s", esp_err_to_name(e));
}

/* ---------------- painel do ensaio ---------------- */

/* Formata em "%.2f", ou "--.--" se o valor nao existe. */
static void fmt(char *dst, size_t n, float v)
{
    if (isnan(v)) snprintf(dst, n, "--.--");
    else          snprintf(dst, n, "%.2f", v);
}

void oled_painel(float vel_gps_kmh, float vel_hall_kmh)
{
    char a[12], b[12];
    fmt(a, sizeof(a), vel_gps_kmh);
    fmt(b, sizeof(b), vel_hall_kmh);

    oled_clear();
    /* O Lucas poe os dois valores LADO A LADO (rotulos em (15,0) e (82,0),
       valores em (0,20) e (70,20), fonte TTF de 22 px). Nos 128 px do
       display isso so cabe enquanto o numero tem 4 caracteres: com
       "72.43" ao lado de "70.26" o segundo valor passa de x=128 e o
       ultimo digito e cortado - verificado renderizando o framebuffer.
       Por isso aqui vai EMPILHADO: rotulo a esquerda, valor grande
       alinhado a direita, uma grandeza por linha. Cabe ate "100.00". */
    int w;

    oled_text(0, 4, "GPS", 1);
    w = oled_text_w(a, 2);
    oled_text(OLED_W - w - 1, 0, a, 2);

    oled_fill_rect(0, 19, OLED_W, 1, true);

    oled_text(0, 27, "HALL", 1);
    w = oled_text_w(b, 2);
    oled_text(OLED_W - w - 1, 23, b, 2);

    oled_fill_rect(0, 42, OLED_W, 1, true);
    oled_text(0, 47, "km/h", 1);
    oled_flush();
}

/* ---------------- task ---------------- */

static void oled_task(void *arg)
{
    for (;;) {
        /* Enquanto a integracao nao existe, o painel mostra NAN -> "--.--".
           Quando o canal do hall e o witmotion_get() entrarem, e aqui que
           os dois valores passam a ser lidos. */
        oled_painel(NAN, NAN);
        vTaskDelay(pdMS_TO_TICKS(OLED_PERIODO_MS));
    }
}

void oled_start(void)
{
    if (!oled_init()) {
        ESP_LOGE(TAG, "display nao inicializou - task nao sobe");
        return;
    }
    /* Core 0, prioridade 3: e a coisa menos urgente do firmware. A
       twai_rx_task (core 1, prio 10) nao pode ser atrasada por um flush
       I2C de ~21 ms. */
    xTaskCreatePinnedToCore(oled_task, "oled", 3072, NULL, 3, NULL, 0);
}

/* ---------------- teste de bancada ---------------- */

static void varredura(void)
{
    if (!s_bus) {
        const i2c_master_bus_config_t bus_cfg = {
            .i2c_port = OLED_I2C_PORT,
            .sda_io_num = OLED_PIN_SDA,
            .scl_io_num = OLED_PIN_SCL,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags.enable_internal_pullup = true,
        };
        if (i2c_new_master_bus(&bus_cfg, &s_bus) != ESP_OK) {
            ESP_LOGE(TAG, "nao consegui abrir a I2C%d", OLED_I2C_PORT);
            return;
        }
    }

    ESP_LOGI(TAG, "varrendo I2C%d (SDA=GPIO%d, SCL=GPIO%d)...",
             OLED_I2C_PORT, OLED_PIN_SDA, OLED_PIN_SCL);
    int n = 0;
    for (uint8_t a = 0x08; a < 0x78; a++) {
        if (i2c_master_probe(s_bus, a, 50) == ESP_OK) {
            const char *quem = "";
            if (a == 0x3C || a == 0x3D) quem = "  <- SSD1306 (display)";
            if (a == 0x36)              quem = "  <- AS5600 (angulo)";
            ESP_LOGI(TAG, "  achei 0x%02X%s", a, quem);
            n++;
        }
    }
    if (n == 0) {
        ESP_LOGE(TAG, "NENHUM dispositivo no barramento. Confira:");
        ESP_LOGE(TAG, "  (a) SDA no GPIO%d e SCL no GPIO%d - trocar os dois"
                 " da exatamente este sintoma", OLED_PIN_SDA, OLED_PIN_SCL);
        ESP_LOGE(TAG, "  (b) GND comum entre display e ESP32");
        ESP_LOGE(TAG, "  (c) VCC do modulo em 3V3");
        ESP_LOGE(TAG, "  (d) pull-up: se o modulo nao tiver 4k7 em SDA/SCL,"
                 " ponha externos - o pull-up interno (~45k) nao sustenta"
                 " 400 kHz");
    } else {
        ESP_LOGI(TAG, "%d dispositivo(s) no barramento", n);
    }
}

void oled_test_run(void)
{
    ESP_LOGW(TAG, "=== TESTE DE BANCADA DO DISPLAY - nao retorna ===");
    varredura();

    if (!oled_init()) {
        ESP_LOGE(TAG, "sem display. Corrija a ligacao e reflasheie.");
        for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
    }

    /* 1) HELLO WORLD, parado por 3 s - prova que escreve na tela. */
    oled_clear();
    int w = oled_text_w("HELLO", 2);
    oled_text((OLED_W - w) / 2, 8, "HELLO", 2);
    w = oled_text_w("WORLD", 2);
    oled_text((OLED_W - w) / 2, 30, "WORLD", 2);
    w = oled_text_w("ESP32 G310", 1);
    oled_text((OLED_W - w) / 2, 52, "ESP32 G310", 1);
    oled_flush();
    ESP_LOGI(TAG, "HELLO WORLD na tela. Se estiver preta: charge pump ou"
             " contraste - mas o I2C respondeu, entao a fiacao esta OK.");
    vTaskDelay(pdMS_TO_TICKS(3000));

    /* 2) Contador + quadro alternando. O contador prova que a tela esta
          sendo ATUALIZADA, nao so escrita uma vez. O quadro piscando nas
          bordas prova que o framebuffer inteiro chega (um flush parcial
          por endereco errado aparece como faixa). */
    uint32_t n = 0;
    for (;;) {
        uint32_t t_s = (uint32_t)(esp_timer_get_time() / 1000000);

        if ((n / 25) % 2 == 0) {
            char linha[24];
            oled_clear();
            oled_text(2, 0, "DISPLAY OK", 1);
            snprintf(linha, sizeof(linha), "%" PRIu32, n);
            oled_text(2, 14, linha, 3);
            snprintf(linha, sizeof(linha), "uptime %" PRIu32 "s", t_s);
            oled_text(2, 44, linha, 1);
            /* moldura: pisca a cada quadro */
            bool on = (n & 1) != 0;
            oled_fill_rect(0, 62, OLED_W, 2, on);
            oled_fill_rect(0, 0, 1, OLED_H, on);
            oled_fill_rect(OLED_W - 1, 0, 1, OLED_H, on);
            oled_flush();
        } else {
            /* 3) Painel do ensaio com numeros sinteticos, para ver o
                  layout do Lucas antes de ter sensor ligado. */
            float v = 40.0f + 35.0f * sinf((float)n / 12.0f);
            oled_painel(v, v * 0.97f);
            oled_text(0, 48, "SIMULADO", 1);
            oled_flush();
        }

        n++;
        if (n % 25 == 0)
            ESP_LOGI(TAG, "quadro %" PRIu32 ", uptime %" PRIu32 " s", n, t_s);
        vTaskDelay(pdMS_TO_TICKS(OLED_PERIODO_MS));
    }
}
