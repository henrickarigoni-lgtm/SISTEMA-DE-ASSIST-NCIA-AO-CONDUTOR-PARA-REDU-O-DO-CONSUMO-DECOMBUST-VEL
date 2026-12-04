#include "multi_did_test.h"
#include "uds_client.h"
#include "isotp.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <inttypes.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "MULTI";

#define REPETICOES      10    // medicoes por caso (a mediana e o que vale)
#define PAUSA_MS        30    // respiro entre requests, so p/ nao empilhar
#define BUF_SZ         256

// ----------------------------------------------------------------------------
//  Casos de teste. A ordem importa: escala aos poucos, para descobrir se a
//  ECU tem um limite (algumas aceitam 2-3 DIDs e recusam mais).
//
//  Os DIDs sao os 9 que respondem hoje (Log_016), separados por ECU: os
//  0x64xx moram na DME (alvo 0x12) e os 0xE0xx no ABS (alvo 0x29). Nao da
//  para misturar os dois numa mesma requisicao - sao ECUs diferentes.
// ----------------------------------------------------------------------------
typedef enum { ALVO_DME = 0, ALVO_ABS, ALVO_KOMBI } alvo_t;

typedef struct {
    const char *nome;
    alvo_t      alvo;            // DME 0x12 / ABS 0x29 / KOMBI 0x60
    uint16_t    dids[8];
    size_t      n;
} caso_t;

static const caso_t g_casos[] = {
    // ---- DME: ja sabemos que so atende o 1o DID. Mantido como referencia. ----
    { "DME   1 did (ref)",   ALVO_DME,   {0x6403}, 1 },
    { "DME   7 dids",        ALVO_DME,   {0x6402, 0x6403, 0x6413, 0x6428,
                                          0x6490, 0x6492, 0x6493}, 7 },

    // ---- ABS: agrupa de verdade. Mede o custo marginal de cada DID extra. ----
    { "ABS   1 did (ref)",   ALVO_ABS,   {0xE0DD}, 1 },
    { "ABS   2 dids",        ALVO_ABS,   {0xE0DD, 0xE0DE}, 2 },
    { "ABS   4 dids",        ALVO_ABS,   {0xE0DD, 0xE0DE, 0xE0E0, 0xE0E2}, 4 },

    // ---- PAINEL (KOMBI, alvo 0x60, resposta 0x660) ----
    // Ele RESPONDEU NRC 0x31 ao 0xE11E, ou seja: esta vivo, so nao tem aquele
    // DID. O 0xE11E veio da heuristica de nome, nunca foi medido.
    //
    // Candidatos abaixo garimpados no g310_sinais_equacoes.csv - sao os que
    // batem com os 7 parametros que o MotoScan mostra no painel:
    //   D122 GWSZ_ANZEIGE_WERT      Gesamtwegstreckenzaehler = hodometro total
    //   E064 TANKGEBER              nivel + resistencia do sensor
    //   E098 TANKGEBER_MR           nivel do tanque (outra variante)
    //   E127 GANG_ANZEIGE_MR        marcha mostrada no painel
    //   E225 TANKANZEIGE_MR_ISO     nivel interno do painel
    //   E11E KOMBI_TASTER_MR        botao (ja deu 0x31, fica de controle)
    //
    // Hodometro e nivel de tanque so existem no painel - servem para validar
    // consumo offline, que e exatamente o que o TCC precisa.
    { "KOMBI D122 hodometro", ALVO_KOMBI, {0xD122}, 1 },
    { "KOMBI E064 tanque",    ALVO_KOMBI, {0xE064}, 1 },
    { "KOMBI E098 tanque MR", ALVO_KOMBI, {0xE098}, 1 },
    { "KOMBI E127 marcha",    ALVO_KOMBI, {0xE127}, 1 },
    { "KOMBI E225 tanque ISO",ALVO_KOMBI, {0xE225}, 1 },
    { "KOMBI E11E botao",     ALVO_KOMBI, {0xE11E}, 1 },
    // O painel agrupa? So faz sentido se pelo menos 2 dos de cima responderem.
    { "KOMBI 3 dids",         ALVO_KOMBI, {0xD122, 0xE098, 0xE127}, 3 },
};
#define N_CASOS (sizeof(g_casos) / sizeof(g_casos[0]))

typedef struct {
    int rtt_ms;         // mediana das respostas POSITIVAS, -1 se nenhuma
    int rtt_nrc_ms;     // mediana das respostas NEGATIVAS, -1 se nenhuma
    int bytes;
    int ecos;           // quantos DIDs pedidos apareceram na resposta
    int nrc;            // NRC da ultima falha (0 se nao houve)
    int n_ok, n_nrc;
} res_t;

static res_t g_res[N_CASOS];

static int cmp_int(const void *a, const void *b)
{
    return (*(const int *)a) - (*(const int *)b);
}

static int mediana(int *v, int n)
{
    if (n <= 0) return -1;
    qsort(v, n, sizeof(int), cmp_int);
    return v[n / 2];
}

// ----------------------------------------------------------------------------
//  Imprime a resposta crua. E o dado mais importante do teste: mesmo que a
//  gente erre a interpretacao, o hex fica no log para reanalise.
// ----------------------------------------------------------------------------
static void dump_hex(const uint8_t *b, int n)
{
    char linha[3 * 16 + 1];
    for (int off = 0; off < n; off += 16) {
        int pos = 0;
        for (int i = off; i < off + 16 && i < n; i++) {
            pos += snprintf(&linha[pos], sizeof(linha) - pos, "%02X ", b[i]);
        }
        linha[pos] = 0;
        ESP_LOGI(TAG, "      [%03d] %s", off, linha);
    }
}

// ----------------------------------------------------------------------------
//  Procura o eco de cada DID pedido dentro da resposta.
//
//  Numa resposta multi-DID valida o payload e
//      <DID1> <dados1> <DID2> <dados2> ...
//  entao cada DID pedido deve aparecer como um par de bytes. Nao da para
//  fatiar os blocos (o tamanho de cada um nao vem declarado na resposta),
//  mas achar os ecos ja responde a pergunta: a ECU atendeu 1 ou N?
//
//  Falso positivo e possivel - um par de bytes de DADO pode calhar de ser
//  igual a um DID. Por isso o hex cru tambem vai para o log.
// ----------------------------------------------------------------------------
static int conta_ecos(const caso_t *c, const uint8_t *b, int n)
{
    int achados = 0;
    for (size_t k = 0; k < c->n; k++) {
        uint8_t hi = (uint8_t)(c->dids[k] >> 8);
        uint8_t lo = (uint8_t)(c->dids[k] & 0xFF);
        int pos = -1;
        for (int i = 0; i + 1 < n; i++) {
            if (b[i] == hi && b[i + 1] == lo) { pos = i; break; }
        }
        if (pos >= 0) {
            achados++;
            ESP_LOGI(TAG, "      eco de 0x%04X no offset %d", c->dids[k], pos);
        } else {
            ESP_LOGW(TAG, "      SEM eco de 0x%04X", c->dids[k]);
        }
    }
    return achados;
}

static void roda_caso(size_t idx, const isotp_link_t *l_dme, const isotp_link_t *l_abs)
{
    const caso_t *c = &g_casos[idx];
    static isotp_link_t l_kombi;
    static bool kombi_pronto = false;
    if (!kombi_pronto) { isotp_init_kombi(&l_kombi); l_kombi.use_padding = false; kombi_pronto = true; }

    const isotp_link_t *link = (c->alvo == ALVO_ABS)   ? l_abs
                             : (c->alvo == ALVO_KOMBI) ? &l_kombi
                                                       : l_dme;

    uint8_t buf[BUF_SZ];
    // Um NRC tambem e um round-trip completo: pergunta, ECU processa,
    // responde. Mede a latencia dela igualzinho a uma resposta positiva -
    // e e a UNICA medida disponivel quando o DID nao existe. A 1a versao
    // deste teste descartava isso e imprimia rtt = -1 para o painel inteiro.
    int amostras[REPETICOES], amostras_nrc[REPETICOES];
    int n_ok = 0, n_nrc = 0, bytes = 0, ecos = 0, nrc = 0;

    ESP_LOGI(TAG, "------------------------------------------------------------");
    ESP_LOGI(TAG, "%s", c->nome);
    for (size_t k = 0; k < c->n; k++) {
        ESP_LOGI(TAG, "      pede 0x%04X", c->dids[k]);
    }

    for (int rep = 0; rep < REPETICOES; rep++) {
        int64_t t0 = esp_timer_get_time();
        int r = uds_read_did_multi(link, c->dids, c->n, buf, sizeof(buf));
        int64_t t1 = esp_timer_get_time();

        if (r > 0) {
            amostras[n_ok++] = (int)((t1 - t0) / 1000);
            if (bytes == 0) {                    // detalha so a primeira que der certo
                bytes = r;
                ESP_LOGI(TAG, "   OK: %d bytes de payload (rtt %d ms)",
                         r, (int)((t1 - t0) / 1000));
                dump_hex(buf, r);
                ecos = conta_ecos(c, buf, r);
            }
        } else {
            nrc = -r;
            // -1 e falha de transporte (timeout), nao resposta da ECU:
            // essa nao entra na estatistica de latencia.
            if (nrc != 1) amostras_nrc[n_nrc++] = (int)((t1 - t0) / 1000);
            if (rep == 0) {
                if (nrc == 0x13) {
                    ESP_LOGW(TAG, "   NRC 0x13 incorrectMessageLength "
                                  "-> esta ECU so aceita 1 DID por request");
                } else if (nrc == 0x31) {
                    ESP_LOGW(TAG, "   NRC 0x31 requestOutOfRange "
                                  "-> algum DID da lista nao existe");
                } else if (nrc == 1) {
                    ESP_LOGW(TAG, "   sem resposta (timeout ou erro de transporte)");
                } else {
                    ESP_LOGW(TAG, "   NRC 0x%02X", nrc);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(PAUSA_MS));
    }

    g_res[idx].rtt_ms     = mediana(amostras, n_ok);
    g_res[idx].rtt_nrc_ms = mediana(amostras_nrc, n_nrc);
    g_res[idx].bytes      = bytes;
    g_res[idx].ecos       = ecos;
    g_res[idx].nrc        = nrc;
    g_res[idx].n_ok       = n_ok;
    g_res[idx].n_nrc      = n_nrc;

    if (n_ok)
        ESP_LOGI(TAG, "   => %d/%d positivas, rtt mediano %d ms",
                 n_ok, REPETICOES, g_res[idx].rtt_ms);
    if (n_nrc)
        ESP_LOGI(TAG, "   => %d/%d negativas (NRC 0x%02X), rtt mediano %d ms "
                      "<- a ECU respondeu, so nao tem o DID",
                 n_nrc, REPETICOES, nrc, g_res[idx].rtt_nrc_ms);
    if (!n_ok && !n_nrc)
        ESP_LOGW(TAG, "   => nenhuma resposta - ECU muda ou fora do barramento");
}


// ============================================================================
//  FASE 2 - a ECU tem OUTRO mecanismo para entregar varios sinais de uma vez?
//
//  O 0x22 multi-DID e o caminho obvio, mas nao e o unico que a ISO 14229
//  oferece. Vale perguntar por estes antes de desistir:
//
//   0x2C  DynamicallyDefineDataIdentifier
//         Voce DEFINE um DID novo (faixa 0xF2xx) montado com pedacos de
//         outros DIDs - "2 bytes do 6403 offset 1, 2 bytes do 6413 offset 1".
//         Depois le esse DID unico com um 0x22 normal. E exatamente o
//         multi-DID, feito do jeito que a norma previu. Se existir aqui, e
//         a solucao.
//
//   0x2A  ReadDataByPeriodicIdentifier
//         Assina e a ECU passa a transmitir sozinha, sem request.
//
//   0x86  ResponseOnEvent
//         Idem, porem disparado por evento em vez de periodo.
//
//  Todos os tres sao VOLATEIS: valem para a sessao atual e somem no proximo
//  reset da ECU. Nada e gravado em memoria permanente, nada e calibracao.
//  Seguro de testar na bancada.
//
//  Muitas ECUs escondem esses servicos atras da sessao estendida (0x10 0x03),
//  entao cada probe roda duas vezes: sessao DEFAULT e depois EXTENDED.
// ============================================================================

static void probe(const isotp_link_t *link, const char *nome,
                  const uint8_t *req, size_t len)
{
    char hexreq[64] = {0};
    int p = 0;
    for (size_t i = 0; i < len && p < (int)sizeof(hexreq) - 4; i++)
        p += snprintf(&hexreq[p], sizeof(hexreq) - p, "%02X ", req[i]);

    ESP_LOGI(TAG, "   %-42s req: %s", nome, hexreq);

    if (isotp_send(link, req, len) < 0) {
        ESP_LOGW(TAG, "      tx falhou");
        return;
    }
    uint8_t resp[BUF_SZ];
    int n = isotp_recv(link, resp, sizeof(resp), 900);
    if (n <= 0) {
        ESP_LOGW(TAG, "      sem resposta (timeout)");
        return;
    }
    if (resp[0] == 0x7F && n >= 3) {
        const char *txt;
        switch (resp[2]) {
        case 0x11: txt = "serviceNotSupported - NAO EXISTE nesta ECU"; break;
        case 0x12: txt = "subFunctionNotSupported"; break;
        case 0x13: txt = "incorrectMessageLength"; break;
        case 0x22: txt = "conditionsNotCorrect"; break;
        case 0x31: txt = "requestOutOfRange - existe, mas o parametro nao"; break;
        case 0x33: txt = "securityAccessDenied - EXISTE, precisa de seed/key"; break;
        case 0x7E: txt = "subFunctionNotSupportedInActiveSession"; break;
        case 0x7F: txt = "serviceNotSupportedInActiveSession - tente 10 03"; break;
        default:   txt = "(ver ISO 14229 tabela A.1)"; break;
        }
        ESP_LOGW(TAG, "      NRC 0x%02X  %s", resp[2], txt);
        return;
    }
    char hexr[80] = {0};
    p = 0;
    for (int i = 0; i < n && p < (int)sizeof(hexr) - 4; i++)
        p += snprintf(&hexr[p], sizeof(hexr) - p, "%02X ", resp[i]);
    ESP_LOGW(TAG, "      >>> POSITIVA (%d B): %s", n, hexr);
}

static void fase2_servicos(const isotp_link_t *dme)
{
    // 0x2C: limpa, define um DID dinamico 0xF200 com rpm (6403 off 1, 2 B)
    // + marcha (6413 off 1, 1 B), e tenta ler. Offsets no 0x2C sao 1-based.
    static const uint8_t r_2C_clear[]  = { 0x2C, 0x03, 0xF2, 0x00 };
    static const uint8_t r_2C_def[]    = { 0x2C, 0x01, 0xF2, 0x00,
                                           0x64, 0x03, 0x01, 0x02,
                                           0x64, 0x13, 0x01, 0x01 };
    static const uint8_t r_2C_read[]   = { 0x22, 0xF2, 0x00 };
    // 0x2A: modo lento (0x01), periodic DID 0x03 (= 0xF203)
    static const uint8_t r_2A[]        = { 0x2A, 0x01, 0x03 };
    // 0x86: liga ResponseOnEvent, subfuncao 0x00 (stopResponseOnEvent) - o
    // mais inofensivo so para ver se o servico existe.
    static const uint8_t r_86[]        = { 0x86, 0x00, 0x00 };

    for (int fase = 0; fase < 2; fase++) {
        if (fase == 1) {
            ESP_LOGW(TAG, "   -- trocando para sessao ESTENDIDA (10 03) --");
            int r = uds_session_control(dme, UDS_SESSION_EXTENDED);
            if (r != 0) {
                ESP_LOGW(TAG, "   sessao estendida recusada (r=%d) - fim da fase 2", r);
                return;
            }
            ESP_LOGW(TAG, "   sessao estendida ACEITA");
        } else {
            ESP_LOGW(TAG, "   -- sessao DEFAULT --");
        }

        probe(dme, "0x2C clear dynamic DID F200",      r_2C_clear, sizeof(r_2C_clear));
        probe(dme, "0x2C define F200 = rpm + marcha",  r_2C_def,   sizeof(r_2C_def));
        probe(dme, "0x22 ler o DID dinamico F200",     r_2C_read,  sizeof(r_2C_read));
        probe(dme, "0x2A read periodic (slow, F203)",  r_2A,       sizeof(r_2A));
        probe(dme, "0x86 response on event (stop)",    r_86,       sizeof(r_86));
    }
}

static void multi_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(3000));    // deixa o barramento assentar

    isotp_link_t l_dme, l_abs;
    isotp_init_dme(&l_dme);
    isotp_init_abs(&l_abs);
    l_dme.use_padding = false;
    l_abs.use_padding = false;

    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  TESTE: a ECU aceita varios DIDs num request 0x22?");
    ESP_LOGW(TAG, "  %d casos x %d repeticoes. Ignicao ligada, OBDLink fora.",
             (int)N_CASOS, REPETICOES);
    ESP_LOGW(TAG, "============================================================");

    for (size_t i = 0; i < N_CASOS; i++) roda_caso(i, &l_dme, &l_abs);

    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  RESULTADO");
    ESP_LOGW(TAG, "  %-24s %6s %6s %6s %5s %s",
             "caso", "rtt+", "rtt-", "bytes", "ecos", "veredito");
    for (size_t i = 0; i < N_CASOS; i++) {
        const caso_t *c = &g_casos[i];
        const res_t  *r = &g_res[i];
        const char *v;
        if (r->rtt_ms < 0 && r->rtt_nrc_ms >= 0) v = "viva, DID nao existe";
        else if (r->rtt_ms < 0)            v = "SEM RESPOSTA";
        else if (r->ecos >= (int)c->n)     v = "TODOS os DIDs vieram";
        else if (r->ecos > 1)              v = "veio parte";
        else if (c->n == 1)                v = "ok (referencia)";
        else                               v = "so o primeiro DID";
        ESP_LOGW(TAG, "  %-24s %6d %6d %6d %5d %s",
                 c->nome, r->rtt_ms, r->rtt_nrc_ms, r->bytes, r->ecos, v);
    }

    // ------------------------------------------------------------------
    //  Comparacao final. So faz sentido se a ECU REALMENTE devolveu todos
    //  os DIDs pedidos - senao estariamos comparando o custo de ler 1 com
    //  o custo de ler N, o que da uma "vitoria" que nao existe.
    //  (Foi exatamente esse o bug da 1a versao deste teste.)
    // ------------------------------------------------------------------
    ESP_LOGW(TAG, "  ----------------------------------------------------------");
    {
        const caso_t *c7 = &g_casos[4];
        const res_t  *r7 = &g_res[4];
        if (r7->rtt_ms > 0 && r7->ecos >= (int)c7->n && g_res[0].rtt_ms > 0) {
            int soma = g_res[0].rtt_ms * (int)c7->n;
            ESP_LOGW(TAG, "  DME: %d DIDs num request .... %d ms", (int)c7->n, r7->rtt_ms);
            ESP_LOGW(TAG, "  DME: %d requests separados ... %d ms", (int)c7->n, soma);
            ESP_LOGW(TAG, "  >>> agrupar na DME vale a pena.");
        } else {
            ESP_LOGW(TAG, "  DME: NAO agrupa - devolveu %d de %d DIDs pedidos.",
                     r7->ecos, (int)c7->n);
            ESP_LOGW(TAG, "  >>> na DME e 1 DID por request, ponto final.");
        }
    }
    // ABS: aqui a comparacao e legitima, os dois ecos vieram.
    if (g_res[6].rtt_ms > 0 && g_res[6].ecos >= 2 && g_res[5].rtt_ms > 0) {
        ESP_LOGW(TAG, "  ABS: 2 DIDs juntos ......... %d ms", g_res[6].rtt_ms);
        ESP_LOGW(TAG, "  ABS: E0DD sozinho .......... %d ms", g_res[5].rtt_ms);
        ESP_LOGW(TAG, "  >>> o ganho de agrupar e so o transporte (~1 request),");
        ESP_LOGW(TAG, "      nao o processamento da ECU - que e por DID.");
    }
    // ------------------------------------------------------------------
    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  FASE 2 - outros servicos que entregam varios sinais");
    ESP_LOGW(TAG, "============================================================");
    fase2_servicos(&l_dme);

    ESP_LOGW(TAG, "============================================================");
    ESP_LOGW(TAG, "  Fim do teste. Reflashe com ENABLE_MULTI_TEST 0 para voltar.");

    vTaskDelete(NULL);
}

void multi_did_test_start(void)
{
    xTaskCreate(multi_task, "multi_did", 6144, NULL, 6, NULL);
}
