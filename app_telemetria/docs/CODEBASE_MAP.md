# CODEBASE_MAP — app_leve (LAV Telemetria)

Gerado pelo Cartographer (chat 1.0 Orquestrador) em 2026-11-09, a partir do `master` `6d372aa`; atualizado com a Fase B (`e655e21`).
Leia isto antes de vasculhar o código. Para atualizar, refaça a varredura dos cabeçalhos e dos
símbolos `LAV.*`. Fora do mapa: `vendor/`, `audio/frases/*/`, `docs/evidencias/`, `exemplos/` e
`js/can_catalogo_dids.js` (gerado).

## Fluxo de dados

```
ESP32 (C) --serial--> pi/ponte_esp32.py --> backend rustfied (Rust, Pi) --Socket.IO "send"-->
  js/conexao.js --> js/dados.js (buffers) + js/canais_vivo.js (por fonte) --> telas (js/telas/*)
CSV de ensaio --> js/csv.js --> js/sessoes.js --> telas Análises / Ensaios / Mapa
```

Contrato ESP32 ↔ Pi: `Notas_Github/40_Implementacao/coordenacao-chats.md`.

## Páginas (entradas)

| Arquivo | Para quê |
|---|---|
| `index.html` | app principal (Pi 1024×600 e navegador); carrega todos os `js/` com cache-bust `?v=` |
| `classico.html` + `app.js` + `grafico.js` + `style.css` | versão antiga "Tempo Real", cópia do app Flutter do Lucas |
| `simulador.html` | gera dados falsos (`js/dados_falsos.js`) |
| `bench.html`, `teste_motor.html` | benchmark e teste do motor de dados, sem tela |

## Núcleo (`js/`) — namespace global `window.LAV`

| Arquivo | Exporta | Papel | Território |
|---|---|---|---|
| `catalogo.js` | `LAV.VARIAVEIS`, `GRUPOS`, `CORES`, `variavel`, `formatar`, `prefs` | fonte única das variáveis exibidas | compartilhado |
| `canais.js` | `LAV.FONTES`, `ESTADOS`, `naFaixa` | completa o catálogo: origem, taxa, estado | motor |
| `can_catalogo.js` | `LAV.CAN`, `CAN_CANAIS_EXTRA` | barramentos, ECUs, endereçamento da G 310 GS | motor |
| `setup_catalogo.js` | `LAV.SETUP`, `pneu`, `tempoMorto`, `interpTabela`… | parâmetros de piloto/moto/sensores | motor |
| `conexao.js` | `LAV.conexao` (`aoReceber(fn)`) | Socket.IO com o backend | motor |
| `dados.js` | `LAV.dados`, `BufferCircular` | histórico ao vivo em buffers de memória fixa | motor |
| `canais_vivo.js` | `LAV.vivo` | canais ao vivo separados por fonte | motor |
| `csv.js` | `LAV.csv` | lê CSV de ensaio (novo e do Lucas) | motor |
| `sessoes.js` | `LAV.sessoes` | ensaios em memória, qualidade por canal | motor |
| `armazem.js` | `LAV.armazem`, `baixar` | perfis e traçados no localStorage + exportar JSON | motor |
| `grafico.js` | `LAV.Grafico` | gráfico ao vivo em canvas | visual |
| `plot.js` | `LAV.Plot` | gráfico de análise (eixo X por série, zoom) | lógica: motor; visual: interface |
| `mapa.js` | `LAV.Mapa` | percurso GPS offline em canvas | motor |
| `mapa_real.js` | `LAV.MapaReal`, `EditorRota` | Leaflet: ruas/satélite e editor de rota | **compartilhado** |
| `orientacao.js` | `LAV.orientacao` | voz ao piloto (regras de teste, ainda não é o MPC) | motor |
| `sim_mpc.js` | `LAV.simMPC` | simulador de recomendações (não é o MPC) | motor |
| `tema.js` | `LAV.tema` | escuro/claro, cores dos canvas | visual |
| `versao.js` | `LAV.versao` | recarrega o Pi quando `versao.json` muda | motor |
| `tracados_referencia.js` | `LAV.TRACADOS_REF` | rota de teste da UFSC Joinville | motor |
| `replay.js` | `LAV.replay` | toca uma sessão (CSV/captura) como se fosse ao vivo; injeta em `conexao.js` (DEMO, selo SIMULADO, nada gravado) | motor |
| `falhas.js` | `LAV.falhas` | 6 tipos de falha e 6 cenários; só atua em quadros do replay (`falha_simulada`) | motor |
| `voltas.js` | `LAV.voltas` | divide em voltas pelo GPS (círculo de largada) e recorta uma volta | motor |
| `dashboard.js` | `LAV.dashboard` | modelo do Dashboard Híbrido: layouts em grade 12×6, sem visual | motor |
| `dados_falsos.js` | `gerarDadoFalso`, `gerarCanFalso` | JSON igual ao do rustfied, para teste | motor |
| `app.js` | `LAV.app`, `telas`, `icone`, `h`, `esc`, `fmt` | menu lateral + rotas `#/tela/subtela` | **compartilhado** |

## Telas (`js/telas/`) — cada uma registra `LAV.telas.<id> = {titulo, icone, ordem, montar, desmontar?, quadro?}`

| Arquivo | id | Conteúdo |
|---|---|---|
| `caracterizacao.js` | `caracterizacao` | Piloto → Moto → Sensores → Traçado (formulários gerados de `LAV.SETUP`) |
| `ao_vivo.js` | `aovivo` | cartões com o último valor e gráficos em tempo real |
| `dashboard.js` | `dashboard` (ordem 3.5) | tela mínima do Dashboard Híbrido e controle do replay |
| `analises.js` | `analises` | sobrepor canais, ensaios e ao vivo |
| `ensaios.js` | `ensaios` | carregar CSV, capturar ao vivo, catálogo com taxa observada |
| `mapa_tracado.js` | `mapa` | mapa real, traçado ativo, posição ao vivo |
| `can.js` | `can` | escolher DIDs/IDs do ESP32 e ver o que chega |
| `orientacao.js` | `orientacao` | ligar e testar a voz, regras, registro |

Arquivos compartilhados (avisar o outro chat antes): `index.html`, `js/app.js`, `js/telas/*` quando a
mudança mistura lógica e visual, e `js/mapa_real.js`.

## Pi e ferramentas

| Arquivo | Papel |
|---|---|
| `pi/ponte_esp32.py` | lê as linhas `$S/$F/$M/$I` do ESP32 (`Leitor`), monta mensagens; `Simulador` com `--simular` (nunca contra o backend real) |
| `tools/empacotar.py` | monta o pacote de publicação numa pasta local (não publica) |
| `tools/gerar_can_catalogo.py` | gera `js/can_catalogo_dids.js` a partir de `g310_sinais_equacoes.csv` |
| `tools/gerar_frases.py` | gera os WAV das frases (Piper) e `audio/frases/indice.json` |

## Testes

- Python: `tests/test_ponte.py` → `python -m unittest discover -s tests`
- JS: `tests/js/{conexao,faseb,gps,orientacao,sim_mpc,versao,vivo}.test.js` (`carregar.js` monta o `LAV` no
  Node) → `node --test "tests/js/*.test.js"`
