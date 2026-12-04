// ===========================================================================
//  map_channel.h - canal do sensor MAP (GM/Delphi Multec, 3 fios)
// ===========================================================================
//  Uso:
//      #include "map_channel.h"
//      map_channel_start();     // sobe a task propria, nao bloqueia
//
//  Hardware (ver canal_map_esp32.pdf, Relatorio_diario):
//      pino C do MAP -> +5 V do regulador
//      pino A do MAP -> GND comum com o ESP32
//      pino B do MAP -> divisor 10 k / (4k7 + 1k8) -> GPIO35 (ADC1_CH7)
//      opcional: mesmo divisor do +5 V -> GPIO32 (ADC1_CH4), canal de
//      referencia que cancela a variacao do regulador.
// ===========================================================================
#pragma once

void map_channel_start(void);
