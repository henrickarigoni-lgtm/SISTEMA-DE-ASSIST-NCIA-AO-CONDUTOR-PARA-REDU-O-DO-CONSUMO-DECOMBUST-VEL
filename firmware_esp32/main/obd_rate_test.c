// Teste de taxa da rotacao na OBD (01/12/2026). Nao retorna. ENABLE_OBD_RATE_TEST 1 em main.c.
// Compara tres jeitos de pedir a rotacao, 150 pedidos cada, e imprime rtt e Hz:
//   A) UDS 0x22 DID 6403 na DME (BMW, alvo 0x12)   -> referencia atual (resposta multi-frame)
//   B) OBD-II modo 01 PID 0C (0x7E0 -> 0x7E8)       -> padrao legislado, resposta de 4 bytes
//   C) 0x2C: DID dinamico F200 = 2 bytes do 6403 e 0x22 F200 (resposta curta)
// Linha de resumo: RATE,<caso>,ok=<n>/<n>,rtt_med_ms=..,rtt_p90_ms=..,hz=..
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "isotp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define N_PED 150

static int cmp(const void *a, const void *b) { int x = *(const int *)a, y = *(const int *)b; return (x > y) - (x < y); }

static int troca(const isotp_link_t *l, const uint8_t *req, size_t n, uint8_t *resp, size_t m)
{
    if (isotp_send(l, req, n) < 0) return -1;
    return isotp_recv(l, resp, m, 300);
}

static void rodada(const char *nome, const isotp_link_t *l, const uint8_t *req, size_t n, uint8_t positivo)
{
    static int rtt[N_PED];
    uint8_t resp[64];
    int ok = 0, exemplo = -1;
    int64_t ini = esp_timer_get_time();
    for (int i = 0; i < N_PED; i++) {
        int64_t t0 = esp_timer_get_time();
        int r = troca(l, req, n, resp, sizeof resp);
        int64_t t1 = esp_timer_get_time();
        if (r > 0 && resp[0] == positivo) { rtt[ok++] = (int)((t1 - t0) / 100); exemplo = r; }
        else {
            if (i < 2) printf("RATE,%s,resp r=%d b0=0x%02X\n", nome, r, r > 0 ? resp[0] : 0);
            if (i >= 4 && ok == 0) break;   // nao responde: nao gasta 150 timeouts
        }
    }
    double dur = (esp_timer_get_time() - ini) / 1e6;
    if (ok) {
        qsort(rtt, ok, sizeof(int), cmp);
        printf("RATE,%s,ok=%d/%d,rtt_med_ms=%.1f,rtt_p90_ms=%.1f,hz=%.1f,bytes=%d\n", nome, ok, N_PED,
               rtt[ok / 2] / 10.0, rtt[ok * 9 / 10] / 10.0, ok / dur, exemplo);
    } else printf("RATE,%s,ok=0/%d (sem resposta positiva)\n", nome, N_PED);
}

void obd_rate_test_run(void)
{
    isotp_init_subscribe();
    vTaskDelay(pdMS_TO_TICKS(1500));
    isotp_link_t dme, obd;
    isotp_init_dme(&dme);  dme.use_padding = false;
    isotp_init_obd2_phys(&obd);
    static const uint8_t uds6403[] = { 0x22, 0x64, 0x03 };
    static const uint8_t pid0c[]   = { 0x01, 0x0C };
    static const uint8_t def2c[]   = { 0x2C, 0x01, 0xF2, 0x00, 0x64, 0x03, 0x01, 0x02 };
    static const uint8_t clr2c[]   = { 0x2C, 0x03, 0xF2, 0x00 };
    static const uint8_t udsF200[] = { 0x22, 0xF2, 0x00 };
    for (;;) {
        rodada("A_UDS_6403", &dme, uds6403, sizeof uds6403, 0x62);
        rodada("B_OBD_PID0C_7E0", &obd, pid0c, sizeof pid0c, 0x41);
        { isotp_link_t obdf; isotp_init_obd2_func(&obdf); rodada("B_OBD_PID0C_7DF", &obdf, pid0c, sizeof pid0c, 0x41); }
        uint8_t r[16];
        static const uint8_t sess3[] = { 0x10, 0x03 }, tp[] = { 0x3E, 0x00 }, sess1[] = { 0x10, 0x01 };
        int s3 = troca(&dme, sess3, sizeof sess3, r, sizeof r);
        printf("RATE,sessao_estendida,r=%d b0=0x%02X b2=0x%02X\n", s3, s3 > 0 ? r[0] : 0, s3 > 2 ? r[2] : 0);
        if (s3 > 0 && r[0] == 0x50) {
            rodada("A2_UDS_6403_estendida", &dme, uds6403, sizeof uds6403, 0x62);
            troca(&dme, tp, sizeof tp, r, sizeof r);
        }
        troca(&dme, clr2c, sizeof clr2c, r, sizeof r);
        { int d0 = troca(&dme, def2c, sizeof def2c, r, sizeof r); printf("RATE,C_def2C_nrc,r=%d nrc=0x%02X\n", d0, d0 > 2 ? r[2] : 0); }
        int d = troca(&dme, def2c, sizeof def2c, r, sizeof r);
        printf("RATE,C_def2C,r=%d b0=0x%02X\n", d, d > 0 ? r[0] : 0);
        if (d > 0 && r[0] == 0x6C) rodada("C_UDS_F200", &dme, udsF200, sizeof udsF200, 0x62);
        troca(&dme, sess1, sizeof sess1, r, sizeof r);   // volta a sessao padrao
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
}
