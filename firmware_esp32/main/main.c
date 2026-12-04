#include "link_uart.h"
#include <inttypes.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/twai.h"
#include "driver/uart.h"
#include "esp_rom_serial_output.h"   // IDF v6: substitui o esp_rom_uart.h, agora deprecado
#include "twai_handler.h"
#include "isotp.h"
#include "did_probe.h"
#include "discover.h"
#include "decod_logger.h"
#include "csv_out.h"
#include "multi_did_test.h"
#include "did_sweep.h"
#include "pipeline_test.h"
#include "bus_scan.h"
#include "id_dump.h"
#include "ids_dme.h"
#include "bico_channel.h"
#include "map_channel.h"
#include "porta_test.h"
#include "max6675.h"
#include "hall_channel.h"
#include "display_oled.h"
#include "as5600.h"

// ============================================================
//  CONFIG — edite estas linhas e reflashe
// ============================================================
#define ATIVA_SAVVY        0   // 1 = sai GVRET p/ SavvyCAN @1Mbps (GVRET_UART_BAUD)
                               // 0 = printa frames no terminal (ver CONSOLE_BAUD abaixo)

#define DECOD_MODE         2   // 0 = decodificador DESLIGADO (so sniffer de frames crus)
                               //
                               // 1 = PASSIVO (recomendado com o OBDLink LX ligado)
                               //     O ESP32 nao transmite NADA. Escuta as respostas
                               //     que a ECU da ao OBDLink e decodifica com a mesma
                               //     tabela de equacoes (decod_logger.c).
                               //     Quem pede os dados e o OBDLink; o ESP32 so ouve.
                               //     Zero colisao - dois testers pedindo UDS no mesmo
                               //     barramento se atropelam (respostas trocadas, NRC).
                               //
                               // 2 = ATIVO (so com o OBDLink DESCONECTADO)
                               //     O ESP32 faz os requests UDS de cada DID habilitado
                               //     e decodifica a propria resposta. Precisa de TX.
                               //
                               // Ligue/desligue cada sinal no campo "enabled" (3o campo)
                               // de g_decod_table[] em decod_logger.c.

#define ENABLE_INTERLEAVED_CAN_MAP  0   // 1 = escuta CAN high por 18 ms apos cada pedido DME

#define CONSOLE_BAUD  1000000  // Baud do console/captura, trocado EM RUNTIME.
                               // Nao mexa no sdkconfig para isto: o valor la
                               // nao gruda (volta para 115200 a cada
                               // regeneracao do kconfig, ja aconteceu 3x).
                               // Aqui e codigo, ninguem sobrescreve.
                               //
                               // 1000000 da divisor exato com o APB a 80 MHz
                               // (80e6/1e6 = 80), melhor que 921600. Se a
                               // ponte USB for CP2102 esse e o teto dela;
                               // caractere corrompido intermitente = cai para
                               // 500000, que tambem e divisor exato.
                               //
                               // O boot da ROM e do 2o estagio ainda sai a
                               // 115200 e aparece picotado no monitor - e
                               // esperado, a troca so vale do app em diante.
                               //
                               // Use o MESMO valor nos dois:
                               //   idf.py -p COM3 monitor -b 1000000
                               //   python capture_log.py --baud 1000000

#define ENABLE_MULTI_TEST  0   // 1 = NAO faz aquisicao. Roda o teste de
                               //     "a ECU aceita varios DIDs num request
                               //     0x22?" (multi_did_test.c), imprime a
                               //     tabela no console e para.
                               //     Exige DECOD_MODE 2, ignicao ligada e
                               //     OBDLink desconectado.
                               // 0 = operacao normal (aquisicao/captura).
                               //
                               // Se der certo, N DIDs passam a custar UM
                               // round-trip em vez de N - o ciclo cai de
                               // 380 ms para perto de 50 ms.

#define ENABLE_DID_SWEEP   0   // 1 = NAO faz aquisicao. Varre o espaco de
                               //     DIDs da ECU escolhida em did_sweep.c
                               //     (SWEEP_ALVO no topo daquele arquivo) e
                               //     lista quem responde. So leitura.
                               //     Tem precedencia sobre ENABLE_MULTI_TEST.
                               // 0 = desligado.

#define ENABLE_PIPE_TEST   0   // 1 = NAO faz aquisicao. Testa a H1 do
                               //     Relatorio_007 2.3: a DME aceita dois
                               //     requests em voo ao mesmo tempo?
                               //     Nao usa o isotp.c - monta os frames na
                               //     mao, porque o isotp_send() limpa a fila
                               //     de RX antes de transmitir e apagaria a
                               //     resposta do 1o pedido.
                               //     Tem precedencia sobre os outros testes.
                               // 0 = desligado.

#define ENABLE_ID_DUMP     0   // 1 = DESPEJO DE SERIE TEMPORAL de alguns CAN
                               //     IDs (lista em id_dump.c). Complementa o
                               //     censo: o censo diz QUAIS bytes variam,
                               //     este diz COMO variam ao longo do tempo -
                               //     que e o unico jeito de separar sinal
                               //     fisico de checksum.
                               //     Passivo. Precedencia sobre o BUS_SCAN.
                               // 0 = desligado.

#define ENABLE_BUS_SCAN    0   // 1 = CENSO DE BARRAMENTO. Para o SEGUNDO
                               //     barramento da moto (o interno, nao o
                               //     OBD). Detecta a velocidade sozinho e
                               //     lista todos os CAN IDs que aparecem,
                               //     com periodo e quais bytes variam.
                               //     Puramente PASSIVO (LISTEN_ONLY) - nao
                               //     transmite nem ACK. Nao exige
                               //     DECOD_MODE 2; na verdade ignora ele.
                               //     Tem precedencia sobre todo o resto.
                               // 0 = desligado.

// 16/09/2026: baixado 2 -> 0 para o religamento com o transceiver SN65HVD230.
// Com o filtro aberto, "faltou ID" e prova de problema de hardware, e nao do
// filtro. Voltar para 2 depois que a captura estiver validada.
#define FILTRO_NIVEL       0   // Quais IDs a rx_task repassa (lista em ids_dme.h).
                               //
                               //  0 = TUDO. 22 IDs, 827 quadros/s.
                               //      Para censo e para procurar ID novo.
                               //
                               //  1 = os 16 da DME. Tira os 6 do ABS/painel.
                               //
                               //  2 = os 12 uteis da DME: 100 Hz + 10 Hz.   <==
                               //      Tira tambem os quatro de 1 Hz (0x380
                               //      VIN, 0x3F8, 0x3FA, 0x410), que sao
                               //      identidade e diagnostico e nao mudam
                               //      dentro de uma volta no quarteirao.
                               //
                               //  3 = so os 5 de 100 Hz. E o conjunto do MPC:
                               //      acelerador + os dois candidatos a
                               //      rotacao (0x194, 0x293).
                               //
                               // O ganho de banda e desprezivel (os de 1 Hz
                               // somam 0,5% do trafego). O ganho e nao ter
                               // ruido no CSV nem na tela, e nao gastar tempo
                               // analisando mensagem que a taxa ja provou nao
                               // ser variavel de controle.
                               //
                               // NAO use nivel != 0 com ENABLE_BUS_SCAN: o
                               // censo precisa ver o barramento inteiro,
                               // inclusive o que ainda nao esta na lista.
                               // (o codigo ja forca 0 nesse caso)

#define ENABLE_CSV_OUT     1   // 1 = alem do log legivel, emite linhas "$S,..."
                               //     na UART para o script Log_data/capture_log.py
                               //     gravar o CSV no PC em tempo real.
                               // 0 = so o log humano.

#define ENABLE_CSV_FRAMES  1   // 1 = tambem emite TODO frame CAN cru ("$F,...").
                               // ATENCAO: a 500 kbps o barramento passa de 2000
                               // frames/s (~80 KB/s). Com CONSOLE_BAUD em 1000000
                               // sobram ~100 KB/s uteis -- da p/ cobrir, mas sem
                               // muita folga. Use o mesmo baud no script
                               // (capture_log.py --baud 1000000), senao o CSV
                               // sai com buracos.

// ------------------------------------------------------------------
//  ENABLE_TERMO — canal de temperatura: termopar tipo K + MAX6675 (SPI
//  bit-bang em GPIO14/13/26, max6675.c). Mesmo sensor do TCC do Lucas,
//  para as duas telemetrias medirem a pastilha com a mesma cadeia.
//  1 = sobe a task de leitura a 4 Hz (limite do CI: conversao de 0,17 a
//      0,22 s). O formato da saida fica em TERMO_CSV, no topo de
//      max6675.c: 0 = tabela legivel no terminal (default), 1 = linhas
//      "$T,<us>,<bruto>,<filtrada>" para o capture_log.py.
//  0 = desligado.
// ------------------------------------------------------------------
#define ENABLE_TERMO       0

// ENABLE_TERMO_TEST — 1 = NAO faz aquisicao. Roda o teste de bancada do
// MAX6675 (quadro cru em hex e bits, uma leitura por segundo, com
// diagnostico de fiacao). NAO retorna: tem precedencia sobre todo o
// resto. Use para validar sensor e ligacao antes de ligar ENABLE_TERMO.
#define ENABLE_TERMO_TEST  0   // 21/10/2026: 0; o teste do Hall e o desta build

// ------------------------------------------------------------------
//  ENABLE_HALL — velocidade da roda por efeito Hall (A3144 unipolar +
//  6 imas de neodimio, hall_channel.c, GPIO22). Mesmo arranjo do TCC do
//  Lucas. Da a velocidade da RODA, independente do ABS - e com ela que
//  se quantifica travamento, comparando com a velocidade da DME no CAN.
//  1 = sobe a ISR de borda de descida e a task de calculo a 10 Hz.
//      Formato da saida em HALL_CSV, no topo de hall_channel.c.
//  0 = desligado.
// ------------------------------------------------------------------
#define ENABLE_HALL        0

// ENABLE_HALL_TEST — 1 = NAO faz aquisicao. Teste de bancada do canal
// Hall: nivel do pino, contagem de bordas e os ultimos intervalos, 1 Hz.
// Serve para conferir que uma volta da roda da exatamente 6 bordas e que
// nenhum ima esta invertido. NAO retorna.
#define ENABLE_HALL_TEST   0   // 21/10/2026: teste de bancada do canal Hall

// ------------------------------------------------------------------
//  ENABLE_OLED - display OLED SSD1306 128x64 por I2C (display_oled.c).
//  Mesmo display do sistema do Lucas (endereco 0x3C).
//  LIGACAO: SDA=GPIO21, SCL=GPIO33, VCC=3V3, GND comum.
//  O SCL NAO e o 22 - aquele e do HALL_GPIO (hall_channel.c).
//  1 = sobe a task do painel (velocidade GPS + Hall) a 5 Hz. Por
//      enquanto os dois campos saem "--.--": a leitura so entra quando
//      hall_channel e o IMU forem ligados ao painel (ver oled_task em
//      display_oled.c).
//  0 = desligado.
// ------------------------------------------------------------------
#define ENABLE_OLED        0

// ENABLE_OLED_TEST - 1 = NAO faz aquisicao. Teste de bancada do display:
// varre o barramento I2C, escreve HELLO WORLD, depois alterna um
// contador (prova que a tela atualiza) com o painel GPS/HALL em valores
// simulados. NAO retorna. Use para validar display e fiacao antes de
// ligar ENABLE_OLED.
#define ENABLE_OLED_TEST   0   // 21/10/2026: 0; o teste do estercamento e o desta build

// ------------------------------------------------------------------
//  ESTERCAMENTO DO GUIDAO — encoder magnetico AS5600 (as5600.c)
//  Mesmo sensor do sistema do Lucas (I2C 0x36, 12 bits, ima de neodimio
//  diametralmente magnetizado sob o sensor, suporte no guidao).
//  LIGACAO: SDA=GPIO21, SCL=GPIO33 (MESMO barramento do OLED, 0x3C),
//           VCC=3V3, GND comum, DIR=GND.
//  1 = sobe a task do canal a 100 Hz com media movel.
//      (200 Hz nao: foi a taxa que matou o encoder anterior do Lucas.)
//  0 = desligado.
// ------------------------------------------------------------------
#define ENABLE_ESTERC      0

// ENABLE_ESTERC_TEST - 1 = NAO faz aquisicao. Teste de bancada do
// sensor de estercamento: varre a I2C, mostra MD/ML/MH + AGC +
// MAGNITUDE por 5 s (saude do ima) e depois imprime o angulo continuo
// com curso, min/max e contagem de saltos. Criterio de aprovacao: girar
// de batente a batente e 'cont' acompanhar sem descontinuidade, nos dois
// sentidos (no guidao da G 310 GS o Lucas mediu ~77 graus de curso).
// NAO retorna.
#define ENABLE_ESTERC_TEST 0
//  TESTE DE PORTAS — diagnostico dos pinos do TWAI (porta_test.c)
//  1 = NAO faz aquisicao. Sobe o TWAI em auto-teste com um jumper entre
//      TX e RX e verifica se os pinos ainda funcionam. Usar depois de
//      trocar o ESP32, ou sempre que rx=0 com o barramento comprovado.
//      O par testado (25/27 ou 18/19) escolhe-se em porta_test.c.
//  0 = operacao normal.
// ------------------------------------------------------------------
#define ENABLE_LAT_TEST    0   // 01/12: grade de 10 ms, H3, H2 e H1 (lat_test.c); NAO retorna
#define ENABLE_OBD_RATE_TEST 0   // 01/12: teste de taxa da rotacao na OBD (obd_rate_test.c); NAO retorna
#define ENABLE_SWAP_TEST   0   // 1 = mede troca OBD<->CAN high e NAO retorna (swap_test.c)
#define ENABLE_PORT_TEST   0

// ------------------------------------------------------------------
//  ENABLE_RX_ATIVIDADE — mede o pino de RX (GPIO27) por 1 s antes de
//  subir o TWAI e diz se chega sinal eletrico. Separa "transceiver
//  mudo" de "taxa errada" sem depender de contador do driver.
//  Nao impede o resto: mede, imprime e segue o fluxo normal.
// ------------------------------------------------------------------
#define ENABLE_RX_ATIVIDADE 0

// ------------------------------------------------------------------
//  ENABLE_TESTE_CRUZADO — 1 = testa GPIO25<->GPIO19 e GPIO27<->GPIO18
//  com dois jumpers, nos dois sentidos. Nao retorna: tem precedencia
//  sobre tudo, inclusive o teste de portas. Transceptor desligado.
// ------------------------------------------------------------------
#define ENABLE_TESTE_CRUZADO 0

// ------------------------------------------------------------------
//  ENABLE_CAN — liga/desliga TODO o lado CAN de uma vez.
//  0 = o TWAI nem sobe. Nada de driver, filtro, logger, ISO-TP, UDS,
//      csv_out nem linha de status. O firmware vira SO o canal do bico.
//      Terminal limpo, nenhuma task disputando o nucleo, e nenhuma
//      duvida sobre quem esta imprimindo o que.
//  1 = operacao normal com CAN.
// ------------------------------------------------------------------
#define ENABLE_CAN         1   // 21/10/2026: 0 p/ o teste do termopar (era 1, com o
                               //             canal do MAP pedindo rotacao por UDS)

// ------------------------------------------------------------------
//  ENABLE_MAP - canal do sensor MAP (GPIO35 / ADC1_CH7, map_channel.c).
//  1 = sobe a task de leitura do MAP. Modo de bancada: use junto com
//      ENABLE_CAN 0 e ENABLE_BICO 0 para o terminal ficar so com o MAP.
//  0 = desligado.
// ------------------------------------------------------------------
#define ENABLE_MAP         0   // 21/10/2026: idem

// ENABLE_MAP_RPM - 1 = o canal do MAP tambem pede a rotacao por UDS.
// Isso sobe o TWAI em modo NORMAL (o ESP32 transmite). Desconecte o OBDLink.
#define ENABLE_MAP_RPM     0   // 21/10/2026: sem CAN nao ha UDS p/ pedir rotacao

#define ENABLE_BICO        1   // 1 = liga o canal ANALOGICO do bico injetor
                               //     (GPIO34 / ADC1_CH6, bico_channel.c).
                               //     Task propria no core 0, independente do
                               //     CAN - roda com o barramento ligado ou nao.
                               //     Modo e formato de saida ficam no topo de
                               //     bico_channel.c (BICO_MODO, BICO_CSV).
                               // 0 = desligado.
                               //
                               // Incompativel com ATIVA_SAVVY=1: o canal do
                               // bico imprime TEXTO na UART0 e o SAVVY usa a
                               // mesma UART como fluxo BINARIO. Ha um #error
                               // abaixo que pega isso.

// TX no barramento e obrigatorio no modo 2 e proibido no modo 1.
// Nao mexa nesta linha - ela deriva do DECOD_MODE acima.
#define ENABLE_UDS_PROBE   (DECOD_MODE == 2)

// ============================================================

#if ATIVA_SAVVY
  #include "gvret_serial.h"
#else
  #include "can_logger.h"
#endif

static const char *TAG = "MAIN";

void app_main(void)
{
    // Troca o baud do console ANTES do primeiro log. O wait_idle drena o que
    // o bootloader deixou na fila - sem ele, a troca corta uma linha no meio
    // e o monitor perde a sincronia.
    esp_rom_output_tx_wait_idle(CONFIG_ESP_CONSOLE_UART_NUM);
    uart_set_baudrate(CONFIG_ESP_CONSOLE_UART_NUM, CONSOLE_BAUD);

    ESP_LOGI(TAG, "=== ESP32 G310 Sniffer === (console @ %d baud)", CONSOLE_BAUD);

#if ENABLE_TERMO_TEST
    // Teste do termopar. Nao toca no TWAI nem no ADC, mas nao retorna -
    // por isso vem antes de tudo.
    max6675_test_run();       // nao retorna
#endif

#if ENABLE_OLED_TEST
    // Teste do display. So mexe na I2C0 (GPIO21/33), mas nao retorna.
    oled_test_run();          // nao retorna
#endif

#if ENABLE_ESTERC_TEST
    // Teste do sensor de estercamento. So mexe na I2C0 (GPIO21/33),
    // mesmo barramento do OLED, mas nao retorna.
    as5600_test_run();        // nao retorna
#endif

#if ENABLE_HALL_TEST
    // Teste do canal Hall. Idem: nao retorna.
    hall_test_run();          // nao retorna
#endif

#if ENABLE_TESTE_CRUZADO
    teste_cruzado();          // nao retorna
#endif

#if ENABLE_RX_ATIVIDADE
    rx_pino_atividade();
#endif

#if ENABLE_LAT_TEST
    { extern void lat_test_run(void); twai_handler_start(true); lat_test_run(); }
#endif

#if ENABLE_OBD_RATE_TEST
    { extern void obd_rate_test_run(void); twai_handler_start(true); obd_rate_test_run(); }
#endif

#if ENABLE_SWAP_TEST
    { extern void swap_test_run(void); swap_test_run(); }
#endif

#if ENABLE_PORT_TEST
    // Diagnostico de pino. Toma o TWAI para si e nao retorna - por isso
    // vem antes de qualquer twai_handler_start().
    porta_test_run();
#endif

#if ATIVA_SAVVY
    ESP_LOGI(TAG, "Modo saida: SavvyCAN (GVRET binario @ %d bps)", GVRET_UART_BAUD);
    ESP_LOGI(TAG, "==> Conecte o SavvyCAN agora (Serial Connection, 1000000 baud)");
#else
    ESP_LOGI(TAG, "Modo saida: terminal (idf.py monitor -p COM3 -b %d)", CONSOLE_BAUD);
    ESP_LOGI(TAG, "==> Frames CAN serao impressos abaixo");
#endif

    // O que esta build REALMENTE vai fazer. Um bloco so, para o banner nao
    // mentir: antes ele anunciava "Decodificador: ATIVO" mesmo quando um
    // modo de teste desviava o decodificador, o que confundia na hora de
    // ler o log.
#if ENABLE_ID_DUMP
    ESP_LOGW(TAG, "MODO: DESPEJO DE SERIE TEMPORAL - passivo, IDs escolhidos");
    ESP_LOGW(TAG, "==> Faca o movimento controlado quando ele mandar");
#elif ENABLE_BUS_SCAN
    ESP_LOGW(TAG, "MODO: CENSO DE BARRAMENTO - passivo, sem aquisicao");
    ESP_LOGW(TAG, "==> Este e o modo para o SEGUNDO barramento (nao o OBD)");
#elif ENABLE_PIPE_TEST
    ESP_LOGW(TAG, "MODO: TESTE DE PIPELINE (H1) - nao ha aquisicao nesta build");
    ESP_LOGW(TAG, "==> DESCONECTE o OBDLink LX: dois testers UDS colidem");
#elif ENABLE_DID_SWEEP
    ESP_LOGW(TAG, "MODO: VARREDURA DE DIDs - nao ha aquisicao nesta build");
    ESP_LOGW(TAG, "==> DESCONECTE o OBDLink LX: dois testers UDS colidem");
#elif ENABLE_MULTI_TEST
    ESP_LOGW(TAG, "MODO: TESTE DE MULTI-DID - nao ha aquisicao nesta build");
    ESP_LOGW(TAG, "==> DESCONECTE o OBDLink LX: dois testers UDS colidem");
#elif DECOD_MODE == 0
    ESP_LOGI(TAG, "MODO: sniffer de frames crus (decodificador desligado)");
#elif DECOD_MODE == 1
    ESP_LOGI(TAG, "MODO: aquisicao PASSIVA - escutando o OBDLink LX");
    ESP_LOGI(TAG, "==> Conecte o OBDLink e peca os dados NELE; o ESP32 so decodifica");
#else
    ESP_LOGI(TAG, "MODO: aquisicao ATIVA - o ESP32 faz os requests");
    ESP_LOGW(TAG, "==> DESCONECTE o OBDLink LX: dois testers UDS colidem");
#endif

    // Os tres testes precisam de TX. Como o ENABLE_UDS_PROBE deriva do
    // DECOD_MODE, deixar o DECOD_MODE fora de 2 sobe o TWAI em LISTEN_ONLY
    // e o teste falha em silencio - os requests nem saem do ESP32.
    // Ja aconteceu; por isso o erro de compilacao abaixo.
#if (ENABLE_BUS_SCAN || ENABLE_ID_DUMP) && (ENABLE_PIPE_TEST || ENABLE_DID_SWEEP || ENABLE_MULTI_TEST)
  #error "BUS_SCAN e ID_DUMP sao passivos e exclusivos: desligue PIPE_TEST, DID_SWEEP e MULTI_TEST."
#endif
#if !ENABLE_BUS_SCAN && !ENABLE_ID_DUMP && (ENABLE_PIPE_TEST || ENABLE_DID_SWEEP || ENABLE_MULTI_TEST) && !ENABLE_UDS_PROBE
  #error "INCOERENCIA: ha um teste habilitado (PIPE/SWEEP/MULTI) mas DECOD_MODE nao e 2. \
O TWAI subiria em LISTEN_ONLY e o teste nao transmitiria nada. Escolha um: \
(a) quer RODAR O TESTE -> ponha DECOD_MODE 2; \
(b) quer SNIFFER/CAPTURA -> ponha ENABLE_PIPE_TEST, ENABLE_DID_SWEEP e ENABLE_MULTI_TEST em 0."
#endif
#if ENABLE_TERMO_TEST && (ENABLE_TERMO || ENABLE_CAN || ENABLE_MAP || ENABLE_BICO || ATIVA_SAVVY)
  #error "ENABLE_TERMO_TEST NAO RETORNA (laco infinito em max6675_test_run). \
Tudo depois dele - CAN, MAP, bico, SAVVY, o proprio canal do termopar - vira \
codigo morto. Zere ENABLE_TERMO, ENABLE_CAN, ENABLE_MAP, ENABLE_BICO e \
ATIVA_SAVVY, ou desligue ENABLE_TERMO_TEST."
#endif
#if ENABLE_HALL_TEST && (ENABLE_TERMO_TEST || ENABLE_HALL || ENABLE_CAN || ENABLE_MAP || ENABLE_BICO || ATIVA_SAVVY)
  #error "ENABLE_HALL_TEST NAO RETORNA (laco infinito em hall_test_run). Tudo \
depois dele vira codigo morto, e com ENABLE_TERMO_TEST junto so o primeiro dos \
dois roda. Zere ENABLE_TERMO_TEST, ENABLE_HALL, ENABLE_CAN, ENABLE_MAP, \
ENABLE_BICO e ATIVA_SAVVY, ou desligue ENABLE_HALL_TEST."
#endif
#if ENABLE_HALL && ATIVA_SAVVY
  #error "ENABLE_HALL imprime TEXTO na UART0 e ATIVA_SAVVY usa a MESMA UART como \
fluxo BINARIO (GVRET); juntos corrompem o stream. Escolha um."
#endif
#if ENABLE_OLED_TEST && (ENABLE_OLED || ENABLE_HALL || ENABLE_HALL_TEST || ENABLE_TERMO || ENABLE_TERMO_TEST || ENABLE_CAN || ENABLE_MAP || ENABLE_BICO || ATIVA_SAVVY)
  #error "ENABLE_OLED_TEST NAO RETORNA (laco infinito em oled_test_run). \
Tudo depois dele e codigo morto. Zere os outros canais ou desligue \
ENABLE_OLED_TEST."
#endif
#if ENABLE_ESTERC_TEST && (ENABLE_ESTERC || ENABLE_OLED || ENABLE_OLED_TEST || ENABLE_HALL || ENABLE_HALL_TEST || ENABLE_TERMO || ENABLE_TERMO_TEST || ENABLE_CAN || ENABLE_MAP || ENABLE_BICO || ATIVA_SAVVY)
  #error "ENABLE_ESTERC_TEST NAO RETORNA (laco infinito em as5600_test_run). \
Tudo depois dele e codigo morto, e com ENABLE_OLED_TEST junto so o primeiro \
dos dois roda. Zere os outros canais ou desligue ENABLE_ESTERC_TEST."
#endif
#if ENABLE_ESTERC && ATIVA_SAVVY
  #error "ENABLE_ESTERC imprime TEXTO na UART0 e ATIVA_SAVVY usa a MESMA UART \
como fluxo BINARIO (GVRET); juntos corrompem o stream. Escolha um."
#endif
#if ENABLE_TERMO && ATIVA_SAVVY
  #error "ENABLE_TERMO imprime TEXTO ($T) na UART0 e ATIVA_SAVVY usa a MESMA \
UART como fluxo BINARIO (GVRET); juntos corrompem o stream. Escolha um."
#endif
#if ENABLE_BICO && ATIVA_SAVVY
  #error "ENABLE_BICO imprime TEXTO na UART0 e ATIVA_SAVVY usa a MESMA UART como \
fluxo BINARIO (GVRET); juntos corrompem o stream e o SavvyCAN nao conecta. \
Escolha um: ATIVA_SAVVY 0 (para ver o bico no terminal) ou ENABLE_BICO 0."
#endif
#if ATIVA_SAVVY && (ENABLE_ID_DUMP || ENABLE_BUS_SCAN || ENABLE_PIPE_TEST || ENABLE_DID_SWEEP || ENABLE_MULTI_TEST)
  #error "SAVVY usa a UART0 como canal BINARIO (GVRET). Qualquer modo que faca \
printf de texto na mesma UART corrompe o fluxo e o SavvyCAN nao conecta. \
Desligue ENABLE_ID_DUMP, ENABLE_BUS_SCAN, ENABLE_PIPE_TEST, ENABLE_DID_SWEEP e \
ENABLE_MULTI_TEST, ou ponha ATIVA_SAVVY em 0. (ENABLE_CSV_OUT ja e neutralizado \
automaticamente em modo SAVVY - nao precisa mexer.)"
#endif

    // Link com o Raspberry Pi (UART2 17/16, SYNC 18). Antes do CAN e do bico.
    link_uart_start();

#if ENABLE_CAN
#if ENABLE_PORT_TEST && (ENABLE_BUS_SCAN || ENABLE_ID_DUMP || ENABLE_PIPE_TEST || \
                        ENABLE_DID_SWEEP || ENABLE_MULTI_TEST || ENABLE_BICO || \
                        ATIVA_SAVVY || DECOD_MODE)
  #error "ENABLE_PORT_TEST toma o TWAI para si e NAO RETORNA (laco infinito em \
porta_test_run). Tudo depois dele - driver, filtro, CSV, decodificador, canal do \
bico - vira codigo morto e a build so faz o diagnostico de pino, em silencio. \
Desligue ENABLE_PORT_TEST, ou zere BUS_SCAN, ID_DUMP, PIPE_TEST, DID_SWEEP, \
MULTI_TEST, BICO, SAVVY e DECOD_MODE."
#endif

    // 1. Driver TWAI + task de RX com fan-out
#if ENABLE_BUS_SCAN || ENABLE_ID_DUMP
    twai_handler_start(false);          // censo e despejo sao sempre passivos
#else
    twai_handler_start(ENABLE_UDS_PROBE || (ENABLE_MAP && ENABLE_MAP_RPM));
#endif

#if ENABLE_INTERLEAVED_CAN_MAP
    // Esta captura transmite UDS na OBD; inicia nela mesmo se CAN_BARRAMENTO=1.
    twai_handler_enable_interleaved_capture(true, 18);
#endif

    // 1b. Filtro de IDs. Tem que vir DEPOIS do driver subir e ANTES dos
    //     consumidores se inscreverem, para nenhum quadro indesejado chegar
    //     a ocupar fila.
#if ENABLE_BUS_SCAN || FILTRO_NIVEL == 0 || (ENABLE_MAP && ENABLE_MAP_RPM)
    ESP_LOGW(TAG, "Filtro: DESLIGADO - repassando o barramento inteiro");
#if ENABLE_MAP && ENABLE_MAP_RPM
    ESP_LOGW(TAG, "  (obrigatorio: a resposta UDS 0x612 nao esta na lista de IDs da DME)");
#endif
#elif FILTRO_NIVEL == 1
    twai_handler_set_filter(g_ids_dme, N_IDS_DME);
    ESP_LOGW(TAG, "Filtro: os %u IDs da DME", (unsigned)N_IDS_DME);
#elif FILTRO_NIVEL == 2
    twai_handler_set_filter(g_ids_dme_uteis, N_IDS_DME_UTEIS);
    ESP_LOGW(TAG, "Filtro: os %u IDs uteis da DME (100 Hz + 10 Hz; "
                  "1 Hz de fora)", (unsigned)N_IDS_DME_UTEIS);
#elif FILTRO_NIVEL == 3
    twai_handler_set_filter(g_ids_dme_rapidos, N_IDS_DME_RAPIDOS);
    ESP_LOGW(TAG, "Filtro: so os %u IDs de 100 Hz da DME",
             (unsigned)N_IDS_DME_RAPIDOS);
#else
  #error "FILTRO_NIVEL deve ser 0, 1, 2 ou 3. Ver ids_dme.h."
#endif

    // 2. Consumidor de saida (cada um se inscreve via twai_subscribe internamente)
#if ATIVA_SAVVY
    gvret_serial_start();
#else
// Com ENABLE_CSV_FRAMES o mesmo quadro ja sai em "$F". Imprimir tambem a
    // linha humana dobra o trafego da UART e e o caminho certo para buraco no
    // CSV, entao o logger humano sai de cena durante a captura de frames.
#if DECOD_MODE == 0 && !ENABLE_BUS_SCAN && !ENABLE_ID_DUMP && !(ENABLE_MAP && ENABLE_MAP_RPM) && !ENABLE_CSV_FRAMES
    // No modo 0 o can_logger e a UNICA saida: sem ele o firmware sobe,
    // entra em LISTEN_ONLY e nao imprime nada - parece travado.
    can_logger_start();
#endif
    //
    // Fora do modo 0 ele fica DESLIGADO de proposito. Ele imprime TODO frame CAN recebido, e isso
    // roda concorrente com a task de decodificacao. Medido: com ele ligado
    // (Log_015) o rtt de CADA DID subiu ~4 ms em relacao ao Log_010, mesmo
    // nos DIDs de frame unico, onde o STmin nao explica nada - e contencao
    // de CPU e do lock de stdout dentro da janela do round-trip.
    // Ligue so para depurar frames crus, nunca durante uma captura.
#endif

    // 3. Saida CSV (antes do decodificador, para nao perder as primeiras linhas)
#if ENABLE_CSV_OUT && !ATIVA_SAVVY && !(ENABLE_MAP && ENABLE_MAP_RPM)
    csv_out_start();
  #if ENABLE_CSV_FRAMES
    csv_out_frames_start();
  #endif
#endif

    // 4. Decodificador de sinais (ver DECOD_MODE no topo)
#if ENABLE_ID_DUMP
    // Despejo passivo de IDs escolhidos.
    id_dump_start();
#elif ENABLE_BUS_SCAN
    // Censo passivo. Nada mais toca o barramento.
    bus_scan_start();
#elif ENABLE_PIPE_TEST
    // Teste exclusivo. NAO chama isotp_init_subscribe(): o modulo usa a
    // propria assinatura em twai_subscribe() e frames crus.
    pipeline_test_start();
#elif ENABLE_DID_SWEEP
    // Varredura exclusiva: nada mais toca o barramento.
    isotp_init_subscribe();
    did_sweep_start();
#elif ENABLE_MULTI_TEST
    // Teste exclusivo: nao sobe o decodificador, para nao disputar o
    // barramento com ele. So a pilha ISO-TP e a task do teste.
    isotp_init_subscribe();
    multi_did_test_start();
#elif DECOD_MODE == 1
    // Passivo: nenhuma transmissao. Basta assinar o fluxo de frames.
    decod_logger_start_passive();
#elif DECOD_MODE == 2
    // Ativo: precisa da pilha ISO-TP para fazer os requests.
    isotp_init_subscribe();
    decod_logger_start();
    //did_probe_start();
    //discover_start();
#endif

#if ATIVA_SAVVY
    // Em modo SavvyCAN o UART vira protocolo binario puro.
    // ESP_LOG mistura texto no meio dos frames e corrompe a parsagem.
    // Pequeno delay p/ drenar logs de startup, depois silencia tudo.
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_log_level_set("*", ESP_LOG_NONE);
#endif

#else   // ENABLE_CAN == 0
    ESP_LOGW(TAG, "CAN DESLIGADO (ENABLE_CAN 0) - so o canal do bico injetor");
#endif  // ENABLE_CAN

    // 5. Canal analogico do bico injetor (GPIO34). Independente do TWAI:
    //    sobe a propria task no core 0, enquanto a rx_task do TWAI fica no 1.
#if ENABLE_BICO
    bico_channel_start();
#endif

    // 6. Canal do sensor MAP (GPIO35). Independente de tudo o mais.
#if ENABLE_MAP
    map_channel_start();
#endif

    // 7. Canal do termopar da pastilha (MAX6675, SPI em GPIO14/13/26).
    //    Independente do TWAI e do ADC - nao disputa nada com MAP nem bico.
#if ENABLE_TERMO
    max6675_start();
#endif

    // 8. Canal Hall de velocidade da roda (GPIO22). So uma ISR de borda
    //    e uma task leve; nao disputa ADC nem TWAI com ninguem.
#if ENABLE_HALL
    hall_channel_start();
#endif

#if ENABLE_OLED
    // I2C0, independente de tudo. Se o display nao responder, oled_start()
    // loga o erro e NAO sobe a task - nao derruba a aquisicao.
    oled_start();
#endif

#if ENABLE_ESTERC
    as5600_channel_start();
#endif

    // Loop de status (so visivel em modo terminal, e so se o CAN estiver ligado)
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10000));
#if !ATIVA_SAVVY && ENABLE_CAN
        // drop DEVE ficar em zero. Qualquer valor diferente significa que a
        // captura esta perdendo quadro por fila cheia - o dado sai furado e
        // nada no CSV avisa. Ver Log_026 (71% perdidos, descoberto tarde).
        ESP_LOGI(TAG, "status: rx=%lu tx=%lu tx_fail=%lu busoff=%lu drop=%lu filtrados=%lu",
                 (unsigned long)twai_get_rx_count(),
                 (unsigned long)twai_get_tx_count(),
                 (unsigned long)twai_get_tx_fail_count(),
                 (unsigned long)twai_get_busoff_count(),
                 (unsigned long)twai_get_drop_count(),
                 (unsigned long)twai_get_filtered_count());
        if (twai_get_drop_count() > 0) {
            ESP_LOGE(TAG, "  ATENCAO: %lu quadros DESCARTADOS por fila cheia. "
                          "A captura esta incompleta.", (unsigned long)twai_get_drop_count());
        }

        twai_status_info_t st;
        if (twai_get_status_info(&st) == ESP_OK) {
            ESP_LOGI(TAG, "state=%d tec=%d rec=%d",
                     st.state, st.tx_error_counter, st.rx_error_counter);
        }
#endif
    }  // fecha o while(1)
}   
