# ESP32 G310 Sniffer

Sniffer CAN bus + probing UDS para BMW G 310 GS, usando ESP-IDF.

## Estrutura

```
esp32_g310_sniffer/
├── CMakeLists.txt           # CMake raiz - define o projeto ESP-IDF
├── sdkconfig.defaults       # Configurações default do FreeRTOS/TWAI/LWIP
├── main/
│   ├── CMakeLists.txt       # Lista de arquivos + componentes requeridos
│   ├── main.c               # app_main + loop de status
│   ├── twai_handler.[ch]    # Driver TWAI (CAN) - RX em task dedicada
│   ├── gvret_serial.[ch]    # Protocolo GVRET via UART p/ SavvyCAN
│   ├── isotp.[ch]           # ISO-TP (transporte UDS)
│   ├── uds_client.[ch]      # Cliente UDS (sessao, RDBI, tester present)
│   └── did_probe.[ch]       # Probing automatico de DIDs
```

## Hardware

- **MCU**: ESP32 (classico)
- **TWAI TX**: GPIO 5 -> transceiver CAN TX
- **TWAI RX**: GPIO 4 <- transceiver CAN RX
- Transceiver recomendado: SN65HVD230 ou TJA1050
- Conectado ao bus 500 kbps da G 310 GS (OBD-II -> pinos CAN-H/CAN-L)

## Como buildar (VS Code + ESP-IDF extension)

1. **IMPORTANTE**: pasta sem acento e sem OneDrive. Recomendado: `C:\esp32_g310_sniffer\`
2. Abrir a pasta no VS Code
3. No painel **ESP-IDF EXPLORER** -> **COMMANDS**:
   - `Select Current Project workspace folder` -> confirma a pasta
   - `Set Espressif Device Target (IDF_TARGET)` -> **esp32**
4. Apaga a pasta `build/` se existir (cache antigo)
5. Clica no icone Build na barra inferior azul
6. Conecta a placa, clica em **detect** para escolher a COM
7. Clica em Flash e depois Monitor

## Modos de operacao

Edita `main.c` na linha:
```c
#define ENABLE_UDS_PROBE  1
```

- `1` = modo NORMAL: TX habilitado, faz probing UDS ativo
- `0` = modo LISTEN_ONLY: so sniffer passivo, nao interfere no barramento

## Correcoes aplicadas nesta versao

1. **`main/CMakeLists.txt`**: adicionados `esp_timer` e `esp_rom` ao `REQUIRES`
2. **`isotp.c`**: trocado `ets_delay_us()` deprecado por `esp_rom_delay_us()` + include `esp_rom_sys.h`
3. **`main.c`** e **`did_probe.c`**: format specifiers trocados por `PRIu32`/`PRIX32` (portabilidade)
4. **`isotp.h`**: adicionado `<stdbool.h>` que faltava
5. **`main.c`**: adicionado `<inttypes.h>` e `driver/twai.h` (usados mas faltavam no include)
