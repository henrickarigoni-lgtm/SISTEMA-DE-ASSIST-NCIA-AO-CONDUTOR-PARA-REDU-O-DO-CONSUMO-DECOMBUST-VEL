#pragma once
/* =====================================================================
 *  display_oled.h — OLED SSD1306 128x64 por I2C
 *
 *  Mesmo display do sistema do Lucas Gabriel Bernardino (SSD1306 128x64
 *  em 0x3C, no mesmo barramento do AS5600). La ele roda em duas versoes,
 *  Python (luma.oled + PIL) e Rust (ssd1306 + embedded-graphics); aqui
 *  e ESP-IDF puro, sem dependencia externa e sem arquivo de fonte.
 *
 *  Padrao dos outros canais do projeto: modulo sem app_main, iniciado
 *  por oled_start() a partir do main.c.
 * ===================================================================== */
#include <stdbool.h>
#include <stdint.h>

#define OLED_W        128
#define OLED_H        64

/* ---------- ciclo de vida ---------- */

/* Sobe I2C + display e limpa a tela. Retorna false se o SSD1306 nao
   responder no barramento (ai o resto das funcoes nao faz nada, em vez
   de travar). Chamar antes de qualquer desenho. */
bool oled_init(void);

/* Sobe a task que mostra o painel do ensaio (velocidade GPS + hall, no
   layout do Lucas). Chama oled_init() por conta propria. */
void oled_start(void);

/* Teste de bancada. NAO retorna: escreve HELLO WORLD, um contador que
   prova que a tela esta sendo atualizada, e depois alterna com o painel
   GPS/HALL. Faz varredura do barramento I2C antes, e diz exatamente o
   que conferir se nao achar o display. Chamar de app_main ANTES de
   qualquer outra coisa. */
void oled_test_run(void);

/* ---------- desenho (framebuffer em RAM, 1 KB) ---------- */

/* Apaga o framebuffer. Nada vai para a tela ate oled_flush(). */
void oled_clear(void);

/* Um pixel. aceso=false apaga. Fora da tela e ignorado. */
void oled_pixel(int x, int y, bool aceso);

/* Texto. A fonte base e 5x7 em celula de 6x8; 'escala' multiplica por
   replicacao de pixel: 1 = 6x8, 2 = 12x16, 3 = 18x24.
   y nao precisa ser multiplo de 8. Retorna o x final (fim do texto). */
int oled_text(int x, int y, const char *s, int escala);

/* Largura em pixels que oled_text() ocuparia - para centralizar. */
int oled_text_w(const char *s, int escala);

/* Retangulo cheio (fundo, barra de nivel, separador). */
void oled_fill_rect(int x, int y, int w, int h, bool aceso);

/* Manda o framebuffer para a tela. UMA transacao I2C de 1024 B. */
void oled_flush(void);

/* ---------- painel do ensaio ---------- */

/* Desenha o painel GPS/HALL no layout do Lucas e da flush. Passar NAN em
   um valor imprime "--.--" naquele campo, em vez de um numero falso. */
void oled_painel(float vel_gps_kmh, float vel_hall_kmh);
