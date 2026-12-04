# Desenvolvimento de um sistema de assistência ao condutor para redução do consumo de combustível

Em uma motocicleta de câmbio manual, a marcha e o momento de soltar o acelerador alteram o consumo, e os estudos com motocicletas medem o consumo sem orientar o condutor.

Este repositório reúne o código do sistema de aquisição de dados e do painel de telemetria do Trabalho de Conclusão de Curso (UFSC).

| Pasta | Conteúdo |
|---|---|
| `firmware_esp32/` | Firmware ESP-IDF 6.0.1 (ESP32): leitura CAN a 500 kbit/s, ISO-TP e UDS (pedido 0x6F1; DME 0x612, ABS 0x629), agenda de DIDs da DME e do ABS, canal analógico do bico injetor (100 kS/s) e saída serial para o Raspberry Pi. O ESP32 envia apenas pedidos UDS de leitura. |
| `pi/` | `ponte_esp32.py`: lê a UART do ESP32 no Raspberry Pi, grava o log JSONL da sessão e repassa os dados ao painel (Socket.IO). |
| `app_telemetria/` | Painel de telemetria em HTML/JS puro (tempo real, CSV, análises), servido pelo nginx no Raspberry Pi. |

A aquisição dos sensores do Pi (IMU/GPS, MAP, pressão de freio) é feita pelo `rustfied`, mantido no
repositório do laboratório e não incluído aqui.

## Compilar o firmware

```
cd firmware_esp32
idf.py build
idf.py -p COM3 flash monitor
```

## Testar o painel sem a moto

Abrir `app_telemetria/index.html?demo=1` ou `app_telemetria/simulador.html` (dados simulados, sempre marcados como tal).
