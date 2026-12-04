#pragma once

// UART0 = USB serial do dev board ESP32
#define GVRET_UART_NUM      0
// 1 Mbps: e a taxa que o SavvyCAN usa no "Standard Serial Mode" do GVRET.
// Nao suba isto sem trocar tambem no SavvyCAN - ele nao negocia velocidade,
// e um baud diferente nao da erro, so entrega lixo (ja aconteceu: a 2 Mbps
// chegavam bytes sem nenhum 0xF1 no meio).
// Folga de sobra: 827 quadros/s x 20 bytes = 165 kbps, 17% de 1 Mbps.
// Bonus: e o MESMO valor de CONSOLE_BAUD em main.c, entao a UART nao muda
// de velocidade no meio do boot.
#define GVRET_UART_BAUD     1000000

void gvret_serial_start(void);

