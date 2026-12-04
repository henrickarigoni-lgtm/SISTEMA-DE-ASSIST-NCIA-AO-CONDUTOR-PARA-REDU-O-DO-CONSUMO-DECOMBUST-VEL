# Revisão de interface, dados e código (nov/2026)

Pedido do Anderson (15/11): interface mais detalhada e elegante, com mostradores de ponteiro
numerados; gráficos em **leitura bruta** (sem suavizar nem agrupar); abrir os registros de bico, CAN e
MAP; simular entradas na rota do Lampert; três rodadas de validação; sem compilar firmware.

- **Branch:** `revisao-ui-dados` · **pasta:** `3 - Integracao_telemetria/app_leve_revisao` · base `ea94c48`.
- **Parte 1 (dados), feita pelo 1.0:** commit `339cccf`. Testes: Python OK, JS 45/45.
- **Não publicado no Pi.** Só junta no `master` com as partes 2 e 3 prontas e testadas.

## 1. O que a parte 1 entregou

| Arquivo | O que mudou |
|---|---|
| `js/plot.js` | Reescrito. Liga as amostras na ordem do arquivo; quebra em `NaN` e em lacuna de tempo (`serie.quebra` = 10× o intervalo mediano); ponto por amostra com zoom; dispersão com todos os pontos; **um eixo Y por painel**; divisões redondas (1-2-5); marcas A/B (clique) com Δt e Hz; zoom em Y (Ctrl+roda); selo "N amostras · bruto". Acima de 40 000 amostras visíveis por série, traço exato por coluna de pixel (primeira, mínima, máxima, última), avisado no selo. |
| `js/tema.js` | Paleta das séries em 8 posições fixas, validada nos dois temas; cores de canvas novas. Série guarda a **posição** (0–7), não a cor. |
| `js/importadores.js` (novo) | Detecta pelo cabeçalho e abre: `*_sinais.csv`, `*_frames.csv`, `*_bico.csv`, `*_dados.csv`, `map_*_map.csv`, `visor_*_eventos.csv`, `visor_*_onda.csv`, `bico_log_18set.csv` e captura crua da serial. `linhaFirmware()` repete as regras da ponte. |
| `js/sessoes.js` | `criarMulti` (cada canal com o seu horário), `deArquivo`, cor estável por sessão, `quebra` por canal. |
| `js/replay.js` | Canais do ESP32 saem no formato da ponte (`amostras: {canal: [[t_ms, v]]}`), cada amostra no seu horário. |
| `js/simulador.js` (novo) | `LAV.simulador.cenario({tracado, sessaoLog, gpsHz})`: cinemática de ponto material no traçado ativo (Lampert, Fig. 28) + registro real reproduzido. Sempre `origem: "simulado"`, com as hipóteses nas notas da sessão. |
| `js/canais.js`, `js/dados.js`, `js/canais_vivo.js` | `LAV.registrarCanal`; `LAV.dados` não trava mais com canal criado depois; `LAV.vivo.ultimo()` devolve também `t`. |
| `js/telas/analises.js`, `ao_vivo.js`, `ensaios.js` | Ligação mínima: `deArquivo`, painéis por unidade, cor presa ao canal (Ao Vivo), filtro nunca volta ligado, ESP32 atualiza a análise ao vivo. |

## 2. Achados da rodada 1 (revisão estática)

| # | Onde | Defeito | Situação |
|---|---|---|---|
| 1 | `dados.js` | Canal dinâmico da ponte (`uds_...`) entrava em `LAV.VARIAVEIS` sem buffer: o laço estourava, `LAV.dados.versao` parava e a Análise ao vivo congelava; "Capturar ao vivo" quebrava. | corrigido |
| 2 | `plot.js` | No modo denso a linha saía do **máximo** da coluna, não da última amostra: traço diagonal que não existe no dado. | corrigido |
| 3 | `plot.js` | Dispersão pulava pontos (`n/8000`). | corrigido |
| 4 | `plot.js` | Vários eixos Y no mesmo quadro (escala arbitrária sugere correlação). | corrigido |
| 5 | `analises.js` | Média móvel e "ocultar fora da faixa" ficavam salvos e voltavam ligados. | corrigido |
| 6 | `analises.js` | Ao vivo só atualizava com dado do Pi (`LAV.dados.versao`); só ESP32 = tela parada. | corrigido |
| 7 | `analises.js` | Cursor no mapa quebrava com ensaio sem distância (`maisProximo(null)`). | corrigido |
| 8 | `csv.js`/`sessoes.js` | O app só abria CSV do Lucas; nenhum registro de bico, CAN ou MAP abria. | corrigido |
| 9 | `analises.js` | Cor da série pela posição na lista: desligar um canal repinta os outros. | **2.1** |
| 10 | `ao_vivo.js` | Cartões refeitos com `innerHTML` a cada 500 ms: toque que cai na troca é perdido (tela do Pi). | **2.2** |
| 11 | `telas/dashboard.js` | Valor velho (até 300 s) aparece como atual; o cabeçalho do arquivo promete "—". | **2.2** |
| 12 | `telas/dashboard.js` | INICIAR LOG grava a 10 Hz o último valor mesmo velho: não é registro bruto. Gravar só amostra nova (`LAV.vivo.ultimo(id).t` mudou). | **2.2** |
| 13 | `telas/dashboard.js` | Agulha com `NaN` fica parada na última posição. | **2.2** |
| 14 | `telas/dashboard.js` | Consumo médio integra tempo real mesmo com replay acelerado. | **2.2** |
| 15 | `analises.js` | Estatísticas recalculadas a cada 400 ms sem nada mudar (pesa no Pi). Usar `plot.versao`. | **2.1** |
| 16 | `mapa.js` | Percurso pula amostras (`n/20000`) e o apontar também (`n/4000`). Desenhar todos os fixes. | **2.1** |
| 17 | `grafico.js` | Legado (só `teste_motor.html`): cores fixas, sem limpeza de observadores. Remover ou marcar. | **2.2** |
| 18 | `pi/ponte_esp32.py` + firmware | `$M` é usado para duas coisas: MAP (9 campos, `map_channel.c`) e monitor do bico (8 campos, `bico_channel.c:686`). A ponte conta o de 8 campos como erro. | **3.1** (contrato) |

## 3. Tarefas por chat

O 2.1 trabalha em `app_leve_revisao` (branch `revisao-ui-dados`). O 2.2 trabalha em `app_leve` (branch `fase-b-interface`, depois de `git merge revisao-ui-dados`). Cada um só mexe nos seus arquivos; o 1.0 junta os dois.

### 2.1 Conectar Raspberry Pi — dados e testes (primeiro)
1. Testes novos em `tests/js/`: `importadores.test.js` (um arquivo real por formato, pulando se a pasta
   não existir), `plot.test.js` (`divisoes`, `quebraDe`, `maisProximo`, `intervalo`), `simulador.test.js`,
   replay multi-taxa, regressão do achado 1.
2. **Rodada 2 (simulação de entradas):** passar **todos** os arquivos de `Log_data/` e `CSV_logger_data/`
   pelos importadores e pelo replay, e conferir: amostras por canal = linhas válidas do arquivo; ordem
   preservada; nenhum valor alterado. Em Python: reconstruir `$S/$F/$I` e passar pelo `Leitor` da ponte
   (mesmos canais e contagens). Guardar a tabela de resultado em `docs/`.
3. Achados 9, 15, 16.
4. Ensaios: `tools/catalogar_logs.py` (lista os registros da pasta do TCC com formato, linhas e data) e
   botões para abrir; cartão "Simulador de entradas" (traçado ativo + registro opcional + GPS 2/10 Hz).
5. Análises: **tabela de registros** do trecho visível (nº, tempo, valor bruto, Δt), em lista virtual.
6. Atualizar `docs/CODEBASE_MAP.md`.

### 2.2 Otimizando Interface — visual (em paralelo, na pasta `app_leve`)
Especificação na seção 4. Entregas: `css/app.css`, `js/mostrador.js` (novo), `js/telas/dashboard.js`,
cartões do Ao Vivo, achados 10, 11, 12, 13, 14, 17 e a **rodada 3** (verificação visual).

### 3.1 Código do firmware
Nada a compilar nesta etapa. Só o achado 18, junto com a tarefa de pinagem que já está na fila.

### 1.0 Orquestrador
Coordenação, nota no Obsidian, conferir as três rodadas e juntar no `master`.

## 4. Especificação do redesenho (2.2)

**Tom:** painel de instrumentos, não painel administrativo. Menos caixas; fios finos; profundidade discreta.

**Cores (manter os nomes das variáveis CSS atuais):**

| Papel | Escuro | Claro |
|---|---|---|
| plano / superfície / elevado | `#0d0d0d` / `#1a1a19` / `#232322` | `#f9f9f7` / `#fcfcfb` / `#f0efec` |
| fio / eixo | `#2c2c2a` / `#383835` | `#e1e0d9` / `#c3c2b7` |
| texto / secundário / apagado | `#f0efec` / `#c3c2b7` / `#898781` | `#0b0b0b` / `#52514e` / `#898781` |
| acento (agulha, ativo) | `#f2682a` | `#d9531c` |
| estado ok / aviso / erro | `#0ca30c` / `#fab219` / `#e5534b` | `#006300` / `#8a5a00` / `#c62828` |

Cor de estado só para estado, sempre com rótulo. Texto nunca usa a cor da série.
Séries: `LAV.tema.serie(0..7)`; a paleta passou no validador nos dois temas (saída abaixo).

**Mostrador (`LAV.Mostrador`):** SVG, varredura de 270°, **números em toda a circunferência**, divisões
maiores e menores, faixas de estado finas, agulha afilada com contrapeso, cubo metálico, leitura digital
exata embaixo, marcas de pico (mín/máx, toque zera). Agulha em camada própria (`transform: rotate`,
transição ~180 ms com leve ultrapassagem); varredura de partida ao abrir a tela; respeitar
`prefers-reduced-motion`. Sem dado ou dado velho (> 2 s): agulha em repouso, leitura "—".
A leitura digital mostra sempre o valor medido, sem interpolar.

**Painel em três vistas** (1024×600 e maiores):
- *Pilotagem:* mapa de navegação + velocímetro grande (0–180 km/h) com marcha e luzes de troca + consumo e freio.
- *Dinâmica:* acelerômetros X, Y e Z (m/s² fora, g dentro), inclinação (roll), dispersão X×Y bruta dos últimos segundos.
- *Motor:* rotação (×1000), MAP (kPa), largura do bico (ms) e leituras de temperatura, tensão, acelerador.

**Movimento:** entrada de tela 200–280 ms (opacidade + 8 px); indicador do menu desliza; só `transform` e
`opacity` (o Pi não aguenta `backdrop-filter`); gráfico ao vivo corre a cada quadro (`plot.seguir`).

**Gráficos:** legenda sempre que houver 2+ séries; leitura no cursor lista todas as séries; grade em fio
sólido; nunca dois eixos Y; números grandes sem `tabular-nums`.

## 5. Validação

| Rodada | Situação | Evidência |
|---|---|---|
| 1. Revisão estática | **feita** | tabela da seção 2 |
| 2. Simulação de entradas | **parcial** | 9 arquivos reais abertos sem erro (tabela abaixo); cenário Lampert + replay de 30 s entregou 4 486 amostras, 0 fora de ordem. Falta rodar a pasta inteira e comparar com a ponte (2.1). |
| 3. Verificação visual | **parcial** | Análises aberta no navegador com registro de MAP: dois painéis, lacuna visível, estatísticas corretas, console sem erro. Falta 1024×600, tema claro e todas as telas (2.2). |

Arquivos abertos na rodada 2 (amostras por canal = linhas do arquivo):

| Arquivo | Formato | Canais | Amostras (base) |
|---|---|---|---|
| `Log_009_..._sinais.csv` | sinais | 15 | 490 |
| `Log_009_..._dados.csv` | grade | 15 (mesmos ids e contagens do `_sinais`) | 490 |
| `Log_032_..._frames.csv` | quadros | 26 (68 749 quadros, 22 IDs) | 9 616 |
| `Log_036_..._bico.csv` | bico_linhas | 14 | 4 126 |
| `Log_038_..._bico.csv` | bico_linhas | 7 (só monitor) | 38 |
| `map_20261020_185512_map.csv` | map | 6 | 3 348 (3 reinícios do relógio) |
| `visor_20260922_215053_eventos.csv` | bico_eventos | 12 | 2 026 (3 com perda) |
| `visor_20260922_215053_onda.csv` | bico_onda | 2 | 14 463 |
| `bico_log_18set.csv` | bico_planilha | 10 | 146 |

Cenário simulado na rota do Lampert (limites do Simulador de MPC: 50 km/h, lateral 2,5, freio 2,0,
aceleração 1,5 m/s²): 1 665 m em 140,1 s, 1 401 linhas a 10 Hz; lateral máxima 2,81 m/s², inclinação
máxima 16,0°. O piloto simulado ultrapassa o limite lateral em 0,31 m/s² porque reage com atraso.

Validador de paleta (escuro `#1a1a19` / claro `#fcfcfb`): faixa de luminosidade, croma, separação para
daltonismo (pior vizinho ΔE 8,4 / 9,1) e visão normal (19,3 / 19,6) **passam** nos dois. No claro, água,
amarelo e magenta ficam abaixo de 3:1 de contraste: por isso a legenda e a tabela são obrigatórias.

## 6. Limites declarados

- A cinemática simulada é modelo: pista plana, sem ruído, IMU no referencial da moto (a orientação real
  da IMU ainda não foi caracterizada). Não serve como dado de ensaio.
- `visor_*_eventos.csv` e a planilha não trazem horário: o tempo é a soma dos períodos (calculado).
- O monitor do bico (`$M` de 8 campos) não traz horário do ESP32: entra pelo horário do PC (~1 s).
- Canais com horário próprio (UDS) não entram em dispersão nem em eixo X = distância: parear amostras
  de horários diferentes seria interpolar.
- O TCC do Lampert não está na pasta do projeto; a rota veio de `js/tracados_referencia.js` (montada no
  editor em 06/11 a partir da Fig. 28).
