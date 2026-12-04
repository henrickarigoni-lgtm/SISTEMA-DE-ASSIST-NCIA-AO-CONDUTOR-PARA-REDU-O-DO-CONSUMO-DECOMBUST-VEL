# Mapa do CAN da BMW G 310 GS (tirado do código e dos relatórios do projeto)

Fontes:
- `codigo_anderson/esp32_g310_sniffer/main/isotp.h`
- `ids_dme.h`
- `DBC/g310_bus2.dbc`
- `g310_sinais_equacoes.csv`
- Relatórios 007, 008 e 015

No app, o mapa está em `js/can_catalogo.js` e `js/can_catalogo_dids.js`. O segundo arquivo é
gerado por `tools/gerar_can_catalogo.py`.

## Os dois barramentos (500 kbps cada)

| | Diagnóstico (conector OBD) | Interno de alta velocidade |
|---|---|---|
| Natureza | Pergunta e resposta (UDS sobre ISO-TP) | Broadcast puro |
| Tráfego espontâneo | Só o 0x130 | 22 IDs, cerca de 827 quadros/s, cerca de 18 % de carga |
| Como o ESP32 participa | Pergunta (modo NORMAL) | Só escuta (LISTEN_ONLY) |
| Limite de taxa | A ECU: rtt ≈ 24,1 ms + 8,25 ms por quadro de continuação | Taxa fixa de cada ID |

- O **0x130** circula nos dois barramentos e serve de régua para alinhar as capturas.
- **Um ESP32 escuta um barramento por vez.** Ver os dois ao mesmo tempo exige dois ESP32 (ou
  alternar entre eles).

## Endereçamento de diagnóstico (BMW Motorrad, ISO-TP estendido)

**Pergunta:** vai no ID **0x6F1**, e o primeiro byte é o alvo.
**Resposta:** volta no ID **0x600 + alvo**.

| ECU | Alvo | Resposta | O que foi confirmado no fio |
|---|---|---|---|
| **DME** (Bosch ME17.2.4) | 0x12 | 0x612 | 6144 DIDs varridos, 402 respondem, 54 com dado real. Faixa **0x64xx**. |
| **ABS** | 0x29 | 0x629 | Tabela do MotoScan, por exemplo 0xE0DD (velocidade das rodas). **Não confirmado.** |
| **Painel (Kombi)** | 0x60 | 0x660 | 26 DIDs: hodômetro 0xD122, tanque 0xE064/0xE068, marcha 0xE127, VIN 0xF190 |

**OBD-II padrão** (ISO 15765-4): pergunta funcional em 0x7DF, física em 0x7E0, resposta em 0x7E8.

**Atenção à faixa de DIDs da DME:** a tabela do MotoScan, e portanto o `decod_logger.c`, usa a
faixa **0x62xx**. Mas a captura do OBDLink mostra que no fio a pergunta é **0x64xx** (por exemplo,
`12 03 22 64 00`), e é essa faixa que responde com dado. Os conjuntos prontos do app usam 0x64xx.

## IDs do barramento interno (Rel. 008)

| Taxa | DME | ABS ou painel |
|---|---|---|
| 100 Hz | 0x10C, 0x110, 0x190, 0x194, 0x293 | 0x120, 0x290 |
| 20 Hz | — | 0x2A0 |
| 10 Hz | 0x130, 0x2AC, 0x2B2, 0x2B4, 0x2BC, 0x2BE, 0x2F8 | 0x2A2, 0x2B0, 0x3FF |
| 1 Hz | 0x380 (VIN), 0x3F8, 0x3FA, 0x410 | — |

**Decodificados até agora:**
- **0x110, b5:** fonte principal do pedido de acelerador. `pct = (b5 − 33) × 0,49505` (33 contagens
  com a manopla solta; 235 no fundo). `b0` é checksum e `b1` contador de vida.
- **0x10C, b5:** cópia reescalada de `0x110.b5`: `0,955 × b5_110 + 29,4`; `b0` checksum e `b1`
  contador. **0x10C.b7** acompanha a manopla de forma não linear; hipótese de pedido de torque,
  fluxo de ar ou abertura da borboleta ainda precisa ser separada com o motor girando.
- **0x190, b3/b4:** acelerador grosso de 12 bits, `raw = (b4 << 4) | (b3 >> 4)`, faixa observada
  1500–1525; resolução inferior à de `0x110.b5`. `b0` checksum e `b1` contador.

**Candidatos a rotação:** 0x194 e 0x293. Precisam de um log com o motor ligado.
Usar `0x6403` como referência de RPM UDS e comparar também `0x10C.b7` com a abertura real da TBI.
Com o motor parado os três sinais de acelerador não distinguem manopla de borboleta.

## Caminho dos dados até o app

O ESP32 imprime linhas de texto na serial (`$S`, `$F`, `$M`, `$I`). A ponte `pi/ponte_esp32.py`
lê essas linhas e envia pelo evento `send` do backend (Socket.IO), com `{fonte: "esp32", barramento, canais, quadros}`.
O app recebe tudo nas telas **Ao Vivo** e **CAN e OBD**.

**No sentido contrário**, a tela **CAN e OBD** envia `{tipo: "can_config"}` pela mesma via. A
ponte salva a configuração, repassa ao ESP32 como uma linha `#CFG {...}` e confirma com
`can_config_ok`. O firmware atual **ainda não lê comandos**. Por enquanto, a lista de DIDs vai
para o ESP32 pelo botão **Exportar did_lista.h**, gravando o firmware de novo.
