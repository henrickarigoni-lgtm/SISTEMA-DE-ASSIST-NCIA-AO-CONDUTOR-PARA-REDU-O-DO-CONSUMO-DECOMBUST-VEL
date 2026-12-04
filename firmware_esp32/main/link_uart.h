// Link ESP32 -> Raspberry Pi (UART2: TX GPIO17 -> Pi GPIO13/pino 33, RX GPIO16 <- Pi GPIO12/pino 32).
// 1 Mbps, uma linha de texto por evento (contrato em rustfied/src/esp32.rs):
//   $S, $F, $I (dados), $Y,seq,t_us (borda do SYNC no GPIO18), $H,t_us (batimento 1 Hz).
// Comandos do Pi (linha terminada em \n): #PING -> $OK,PING ; #STATUS -> $OK,STATUS,...
#pragma once
#include <stdarg.h>

#define LINK_UART_NUM   2
#define LINK_TX_GPIO    17
#define LINK_RX_GPIO    16
#define LINK_SYNC_GPIO  18
#define LINK_BAUD       1000000

void link_uart_start(void);
// printf que vai para o console (UART0) E para o Pi (UART2).
void link_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
