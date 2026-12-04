// Testes de latencia da OBD (01/12/2026). Nao retorna. ENABLE_LAT_TEST 1 em main.c.
// 1) GRADE: atraso fixo d (0..12 ms) antes de cada pedido 22 6403 -> rtt por d. Se a DME roda
//    numa grade de 10 ms, o rtt salta ~10 ms em algum d (k=0 <-> k=1).
// 2) H3: malha fechada de fase (rtt > 32 ms -> atraso += 1 ms mod 10) contra atraso zero.
// 3) H2: pedido ao ABS (E0DD, cru) disparado junto com o da DME (6403); mede se o ABS responde
//    enquanto a DME processa (as respostas vem em 0x629 e 0x612, nao colidem).
// 4) H1: chama o pipeline_test.c (dois pedidos na mesma DME, defasados).
// Linhas de resumo comecam com GRADE, H3, H2 (o H1 imprime o formato proprio).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "isotp.h"
#include "uds_client.h"
#include "twai_handler.h"
#include "pipeline_test.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

static int cmpi(const void *a, const void *b) { int x = *(const int *)a, y = *(const int *)b; return (x > y) - (x < y); }
static isotp_link_t dme, abs_;
static uint8_t buf[64];

static int rtt_6403(void)   // 0,1 ms
{
    int64_t t0 = esp_timer_get_time();
    int r = uds_read_did(&dme, 0x6403, buf, sizeof buf);
    int64_t t1 = esp_timer_get_time();
    return r > 0 ? (int)((t1 - t0) / 100) : -1;
}

static void resumo(const char *tag, int d, int *v, int n, double hz)
{
    if (!n) { printf("%s,d=%d,sem resposta\n", tag, d); return; }
    qsort(v, n, sizeof(int), cmpi);
    int baixo = 0; for (int i = 0; i < n; i++) if (v[i] < 320) baixo++;
    printf("%s,d=%d,n=%d,rtt_med=%.1f,min=%.1f,max=%.1f,frac_k0=%.0f%%,hz=%.1f\n", tag, d, n,
           v[n / 2] / 10.0, v[0] / 10.0, v[n - 1] / 10.0, 100.0 * baixo / n, hz);
}

static void grade(void)
{
    static int v[40];
    for (int d = 0; d <= 12; d++) {
        int n = 0; int64_t ini = esp_timer_get_time();
        for (int i = 0; i < 40; i++) {
            esp_rom_delay_us(d * 1000);
            int r = rtt_6403(); if (r > 0) v[n++] = r;
        }
        resumo("GRADE", d, v, n, n / ((esp_timer_get_time() - ini) / 1e6));
    }
}

static void h3(void)
{
    static int v[300];
    for (int modo = 0; modo < 2; modo++) {
        int n = 0, atraso = 0; int64_t ini = esp_timer_get_time();
        for (int i = 0; i < 300; i++) {
            if (modo) esp_rom_delay_us(atraso * 1000);
            int r = rtt_6403();
            if (r > 0) { v[n++] = r; if (modo && r > 320) atraso = (atraso + 1) % 10; }
        }
        resumo(modo ? "H3_malha_fechada" : "H3_sem_atraso", atraso, v, n, n / ((esp_timer_get_time() - ini) / 1e6));
    }
}

static void tx_cru(uint32_t id, const uint8_t *d, uint8_t n)
{
    twai_message_t m = { 0 };
    m.identifier = id; m.data_length_code = n; memcpy(m.data, d, n);
    twai_transmit(&m, pdMS_TO_TICKS(10));
}

static void h2(void)
{
    static int abs_so[30], dme_v[30], abs_v[30], ciclo[30];
    int na = 0;
    for (int i = 0; i < 30; i++) {   // ABS sozinho, referencia
        int64_t t0 = esp_timer_get_time();
        int r = uds_read_did(&abs_, 0xE0DD, buf, sizeof buf);
        if (r > 0) abs_so[na++] = (int)((esp_timer_get_time() - t0) / 100);
    }
    QueueHandle_t tap = twai_subscribe(64);
    static const uint8_t req_abs[] = { 0x29, 0x03, 0x22, 0xE0, 0xDD };
    static const uint8_t fc_abs[]  = { 0x29, 0x30, 0x00, 0x00 };
    int n = 0;
    for (int i = 0; i < 30; i++) {
        xQueueReset(tap);
        int64_t t0 = esp_timer_get_time();
        tx_cru(0x6F1, req_abs, sizeof req_abs);          // ABS primeiro (cru) ...
        int r = uds_read_did(&dme, 0x6403, buf, sizeof buf);   // ... e a DME logo em seguida
        int64_t t1 = esp_timer_get_time();
        int total = -1, rec = 0; int64_t t_fim = -1; can_frame_ts_t f;
        int64_t limite = esp_timer_get_time() + 150000;
        while (esp_timer_get_time() < limite) {
            if (xQueueReceive(tap, &f, pdMS_TO_TICKS(5)) != pdTRUE) continue;
            if (f.msg.identifier != 0x629 || f.msg.data_length_code < 2) continue;
            uint8_t pci = f.msg.data[1] & 0xF0;
            if (pci == 0x00) { t_fim = f.timestamp_us; break; }                       // SF
            if (pci == 0x10) { total = ((f.msg.data[1] & 0x0F) << 8) | f.msg.data[2]; rec = 5; tx_cru(0x6F1, fc_abs, sizeof fc_abs); }
            else if (pci == 0x20 && total > 0) { rec += 6; if (rec >= total) { t_fim = f.timestamp_us; break; } }
        }
        if (r > 0 && t_fim > 0) {
            int abs_ms10 = (int)(((uint32_t)t_fim - (uint32_t)t0) / 100);
            int dme_ms10 = (int)((t1 - t0) / 100);
            dme_v[n] = dme_ms10; abs_v[n] = abs_ms10; ciclo[n] = dme_ms10 > abs_ms10 ? dme_ms10 : abs_ms10; n++;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (na) { qsort(abs_so, na, sizeof(int), cmpi); }
    if (n) {
        qsort(dme_v, n, sizeof(int), cmpi); qsort(abs_v, n, sizeof(int), cmpi); qsort(ciclo, n, sizeof(int), cmpi);
        printf("H2,ok=%d/30,abs_sozinho_med=%.1f,dme_med=%.1f,abs_em_paralelo_med=%.1f,ciclo_paralelo_med=%.1f\n",
               n, na ? abs_so[na / 2] / 10.0 : -1.0, dme_v[n / 2] / 10.0, abs_v[n / 2] / 10.0, ciclo[n / 2] / 10.0);
    } else printf("H2,ok=0/30 (ABS nao respondeu em paralelo; abs_sozinho_ok=%d)\n", na);
}

void lat_test_run(void)
{
    isotp_init_subscribe();
    vTaskDelay(pdMS_TO_TICKS(1500));
    isotp_init_dme(&dme);  dme.use_padding = false;
    isotp_init_abs(&abs_); abs_.use_padding = false;
    printf("LAT,inicio\n");
    grade();
    h3();
    h2();
    printf("LAT,fim_grade_h3_h2; iniciando H1 (pipeline_test)\n");
    pipeline_test_start();
    for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}
