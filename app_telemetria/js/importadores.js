// =====================================================================================
// IMPORTADORES: abrem no app os registros que ja existem na pasta do TCC, cada um no formato em
// que foi gravado. Nada e reamostrado, mediado nem preenchido: cada canal fica com as SUAS
// amostras, no SEU horario, na ordem do arquivo.
//
// Formatos reconhecidos pelo cabecalho (LAV.importar.detectar):
//   sinais        Log_data/*_sinais.csv   ts_pc_iso,t_ms,ecu,did,tabela,sinal,valor       (UDS, formato longo)
//   quadros       Log_data/*_frames.csv   ts_pc_iso,t_ms,can_id,dlc,bytes                 (CAN cru)
//   bico_linhas   Log_data/*_bico.csv     ts_pc_iso,linha   (linhas "$I"/"$M" do firmware, como sairam)
//   grade         Log_data/*_dados.csv    tempo_s,t_ms,<sinais>,idade_<sinal>...          (grade de 10 Hz do capture_log.py)
//   map           CSV_logger_data/map_*_map.csv        t_us,V_sensor,V_5V,P_media_kPa,...
//   bico_eventos  CSV_logger_data/visor_*_eventos.csv  n,t_subida_us,larg_90_ms,larg_50_ms,...
//   bico_onda     CSV_logger_data/visor_*_onda.csv     evento,t_abs_us,raw,V_bico
//   bico_planilha CSV_logger_data/bico_log_18set.csv   n,t_subida_us,larg_50_ms,periodo_ms,rpm,...
//   serial        texto com linhas "$S/$F/$M/$I" do firmware (captura crua da porta serial)
//   lucas         CSV do rustfied/backend (coluna Horario + nomes do catalogo): segue por LAV.csv.ler
//
// As linhas do firmware passam por LAV.importar.linhaFirmware, que repete as regras de validacao
// da ponte (pi/ponte_esp32.py, Leitor.linha) e da os MESMOS nomes de canal. tests/ compara os dois.
// Diferencas declaradas em relacao a ponte:
//   - a ponte guarda t em ms inteiros; aqui o horario do bico e do MAP fica em microssegundos;
//   - "$M" com 8 campos e o monitor do bico (bico_channel.c: media, V no pino, V na ECU, min, max,
//     pico a pico, eventos). A ponte so conhece o "$M" de 9 campos (MAP) e conta o outro como erro;
//   - campos que a ponte descarta ($I: t_alto, vmax, vmin; $M: tensoes, min, max) viram canais extras.
//
// Relogio: t_ms / t_us sao do ESP32 (desde o boot). Se o relogio VOLTA no meio do arquivo (o ESP32
// reiniciou), comeca um novo trecho, posicionado pelo horario do PC quando o arquivo traz um.
// =====================================================================================
"use strict";

LAV.importar = (() => {
  // nomes em portugues que o Anderson definiu em Log_data/nomes_pt.py (sinal UDS -> coluna)
  const NOMES_PT = Object.fromEntries(("STAT_DREHZAHL_MOTOR_WERT=rpm_motor;STAT_DREHZAHL_LEERLAUF_SOLL_WERT=rpm_marcha_lenta_alvo;STAT_DREHZAHL_NOCKENWELLE_WERT=rpm_arvore_comando;" +
    "STAT_ZUENDUNG_WINKEL_IST_WERT=ignicao_avanco_grau;STAT_ZUENDUNG_SCHLIESSZEIT_ZUENDSPULEN_WERT=ignicao_tempo_carga_ms;STAT_EINSPRITZUNG_DAUER_BANK1_WERT=injecao_duracao_ms;" +
    "STAT_EINSPRITZUNG_DAUER_BANK2_WERT=injecao_duracao_b2_ms;STAT_DRUCK_KRAFTSTOFF_WERT=pressao_combustivel_bar;STAT_BREITBANDLAMBDASONDE_IST_LAMBDA_BANK1_WERT=lambda_banda_larga;" +
    "STAT_BREITBANDLAMBDASONDE_IST_LAMBDA_BANK2_WERT=lambda_banda_larga_b2;STAT_LAMBDAREGELUNG_BANK1_FAKTOR_WERT=lambda_fator_correcao;STAT_LAMBDAREGELUNG_BANK2_FAKTOR_WERT=lambda_fator_correcao_b2;" +
    "STAT_LAMBDA_ROHWERT_WERT=lambda_bruto;STAT_DRUCK_UMGEBUNG_WERT=pressao_ambiente_hPa;STAT_DROSSELKLAPPE1_KANAL1_WERT=borboleta_pct;STAT_DROSSELKLAPPE1_KANAL2_WERT=borboleta_ch2_pct;" +
    "STAT_FAHRWERTGEBER_ISTWERT_WERT=punho_acelerador_pct;STAT_LAST_LEERLAUF=carga_marcha_lenta;STAT_LAST_VOLLLAST=carga_plena;STAT_TEMPERATUR_MOTOR_WERT=temp_motor_C;" +
    "STAT_TEMPERATUR_ANSAUGLUFT_WERT=temp_ar_admissao_C;STAT_TEMPERATUR_OEL_WERT=temp_oleo_C;STAT_AUSSENTEMP_WERT=temp_externa_C;STAT_GETRIEBE_ISTGANG=marcha;STAT_GANG=marcha_painel;" +
    "STAT_SCHALTER_KUPPLUNG=embreagem;STAT_SCHALTER_KUPPLUNG_2=embreagem_2;STAT_GESCHWINDIGKEIT_RAD_VORNE_WERT=vel_roda_diant_kmh;STAT_GESCHWINDIGKEIT_RAD_HINTEN_WERT=vel_roda_tras_kmh;" +
    "STAT_GESCHWINDIGKEIT_FZG_WERT=vel_veiculo_kmh;STAT_FAHRZEUG_GESCHWINDIGKEIT_WERT=vel_veiculo_dme_kmh;STAT_V_RAD_VORNE_WERT=vel_roda_diant_2_kmh;STAT_V_RAD_HINTEN_WERT=vel_roda_tras_2_kmh;" +
    "STAT_DRUCK_STEUERKREIS_VORNE_WERT=pfreio_comando_diant_bar;STAT_DRUCK_STEUERKREIS_HINTEN_WERT=pfreio_comando_tras_bar;STAT_DRUCK_RADKREIS_VORNE_WERT=pfreio_roda_diant_bar;" +
    "STAT_DRUCK_RADKREIS_HINTEN_WERT=pfreio_roda_tras_bar;STAT_BREMSEN=freios_estado;STAT_SCHALTER_BREMSLICHT_VORN=freio_manete;STAT_SCHALTER_BREMSLICHT_HINTEN=freio_pedal;" +
    "STAT_BREMSS_HAND_EIN=freio_manete_2;STAT_BREMSS_FUSS_EIN=freio_pedal_2;STAT_SENSORBOX_SCHRAEGLAGE_WERT=inclinacao_grau;STAT_SPANNUNG_BATTERIE_WERT=tensao_bateria_V;" +
    "STAT_SPANNUNG_WERT=tensao_abs_V;STAT_FUELLSTAND_TANK_WERT=nivel_tanque_L;STAT_TANKINHALT_WERT=conteudo_tanque_L").split(";").map((p) => p.split("=")));
  const SINAL_DE_NOME = Object.fromEntries(Object.entries(NOMES_PT).map(([s, n]) => [n, s]));
  const ROTULOS = {
    rpm_marcha_lenta_alvo: "Rotação alvo de marcha lenta", rpm_arvore_comando: "Rotação da árvore de comando", ignicao_avanco_grau: "Avanço de ignição",
    ignicao_tempo_carga_ms: "Tempo de carga da bobina", injecao_duracao_b2_ms: "Duração da injeção, banco 2 (ECU)", lambda_banda_larga: "Lambda (sonda de banda larga)",
    lambda_fator_correcao: "Fator de correção da lambda", lambda_bruto: "Lambda (valor bruto)", pressao_ambiente_hPa: "Pressão ambiente", borboleta_pct: "Borboleta",
    pfreio_comando_diant_bar: "Freio: pressão no circuito de comando dianteiro", pfreio_comando_tras_bar: "Freio: pressão no circuito de comando traseiro",
    pfreio_roda_diant_bar: "Freio: pressão no circuito da roda dianteira", pfreio_roda_tras_bar: "Freio: pressão no circuito da roda traseira",
    inclinacao_grau: "Inclinação (caixa de sensores)", temp_externa_C: "Temperatura externa", nivel_tanque_L: "Nível do tanque",
  };
  const SUFIXOS = [["_kmh", "km/h"], ["_bar", "bar"], ["_hPa", "hPa"], ["_ms", "ms"], ["_grau", "°"], ["_C", "°C"], ["_V", "V"], ["_L", "L"], ["_pct", "%"]];
  const unidadeDoNome = (nome) => (nome.startsWith("rpm_") ? "rpm" : (SUFIXOS.find(([s]) => nome.endsWith(s)) || [0, ""])[1]);

  // canais que so existem nos registros: [rotulo, unidade, fonte, casas, grupo]
  const EXTRA = {
    bico_t_alto_ms: ["Bico: tempo em nível alto", "ms", "bico", 3], bico_vmax_v: ["Bico: tensão máxima do ciclo", "V", "bico", 2],
    bico_vmin_v: ["Bico: tensão mínima do ciclo", "V", "bico", 2], bico_larg90_ms: ["Bico: largura do pulso (90%)", "ms", "bico", 3],
    bico_t_subida_us: ["Bico: tempo de subida", "µs", "bico", 1], bico_t_descida_us: ["Bico: tempo de descida", "µs", "bico", 1],
    bico_v_base_v: ["Bico: tensão de repouso (V_base / V_repouso)", "V", "bico", 2], bico_v_fundo_v: ["Bico: tensão de fundo (V_fundo)", "V", "bico", 2],
    bico_v_plato_v: ["Bico: tensão de platô (V_plato)", "V", "bico", 2], bico_v_fly_v: ["Bico: pico de retorno (V_fly)", "V", "bico", 2],
    bico_perda: ["Bico: evento com perda de amostra no ADC (1 = sim)", "", "bico", 0], bico_evento_n: ["Bico: número do evento", "", "bico", 0],
    bico_onda_v: ["Bico: forma de onda (tensão)", "V", "bico", 2], bico_onda_raw: ["Bico: forma de onda (ADC bruto)", "contagens", "bico", 0],
    bico_mon_v_ecu: ["Bico, monitor de 1 s: tensão média na ECU", "V", "bico", 2], bico_mon_v_pino: ["Bico, monitor de 1 s: tensão média no pino", "V", "bico", 4],
    bico_mon_raw_med: ["Bico, monitor de 1 s: ADC médio", "contagens", "bico", 1], bico_mon_raw_min: ["Bico, monitor de 1 s: ADC mínimo", "contagens", "bico", 0],
    bico_mon_raw_max: ["Bico, monitor de 1 s: ADC máximo", "contagens", "bico", 0], bico_mon_raw_pp: ["Bico, monitor de 1 s: ADC pico a pico", "contagens", "bico", 0],
    bico_mon_eventos: ["Bico, monitor de 1 s: eventos contados", "", "bico", 0],
    map_v_sensor: ["MAP: tensão do sensor", "V", "map", 4], map_v_5v: ["MAP: alimentação medida (5 V)", "V", "map", 4],
    map_pmin_kpa: ["MAP: pressão mínima na janela", "kPa", "map", 2], map_pmax_kpa: ["MAP: pressão máxima na janela", "kPa", "map", 2],
    map_rpm: ["MAP: rotação informada na linha", "rpm", "map", 0], map_rtt_us: ["MAP: tempo da consulta de rotação", "µs", "map", 0],
  };
  const GRUPO_FONTE = { bico: "BICO (REGISTRO)", map: "MAP (REGISTRO)" };

  function registrarExtra(id) {
    const e = EXTRA[id];
    if (e) LAV.registrarCanal(id, { rotulo: e[0], unidade: e[1], fonte: e[2], casas: e[3], grupo: GRUPO_FONTE[e[2]], obs: "Campo do registro que a ponte do ESP32 não repassa ao vivo." });
  }
  function registrarUds(canal, ecu, did, sinal) {
    if (LAV.variavel[canal]) return;
    const nome = NOMES_PT[sinal];
    LAV.registrarCanal(canal, { rotulo: (nome && ROTULOS[nome]) || `${ecu} 0x${did} ${sinal}`, unidade: nome ? unidadeDoNome(nome) : "", fonte: "uds", grupo: "UDS (REGISTRO)",
      obs: `Sinal ${sinal} (${ecu}, DID 0x${did}).${nome ? ` Coluna "${nome}" em Log_data/nomes_pt.py.` : ""}` });
  }
  const canalUds = (did, sinal) => LAV.CAN?.sinalParaCanal?.[sinal] || `uds_${did.toLowerCase()}_${sinal.toLowerCase()}`;
  // DID de um sinal pelo catalogo (prefere a faixa que responde no fio); null se nao estiver la
  function didDoSinal(sinal) {
    let achado = null;
    for (const d of LAV.CAN_DIDS || []) if (d[3] === sinal) { if (d[11] === "responde") return d[0]; achado ||= d[0]; }
    return achado;
  }

  // ---------------- validacao de campo (mesmas regras da ponte) ----------------
  class LinhaInvalida extends Error {}
  const RE_INT = /^-?\d+$/, RE_NUM = /^[+-]?(\d+\.?\d*|\.\d+)([eE][+-]?\d+)?$/, RE_HEX = /^[0-9a-fA-F]*$/;
  function int(txt, minimo = 0, maximo = null) {
    const t = (txt ?? "").trim();
    if (!RE_INT.test(t)) throw new LinhaInvalida(`inteiro inválido: "${txt}"`);
    const v = parseInt(t, 10);
    if (v < minimo || (maximo !== null && v > maximo)) throw new LinhaInvalida(`fora do limite: ${v}`);
    return v;
  }
  function num(txt) {
    const t = (txt ?? "").trim();
    if (!RE_NUM.test(t)) throw new LinhaInvalida(`número inválido: "${txt}"`);
    const v = Number(t);
    if (!Number.isFinite(v)) throw new LinhaInvalida(`número não finito: "${txt}"`);
    return v;
  }
  function hex(txt, minimo, maximo) {
    if (!RE_HEX.test(txt) || txt.length < minimo || txt.length > maximo) throw new LinhaInvalida(`hex inválido: "${txt}"`);
    return txt.toUpperCase();
  }

  // Uma linha do firmware -> registro. null = nao e linha de dado (log humano); {ignorada} = "$X"
  // ainda nao usado; {erro} = linha de dado invalida. t em segundos (relogio do ESP32).
  function linhaFirmware(txt) {
    const lin = String(txt).trim();
    if (!lin.startsWith("$")) return null;
    const p = lin.split(",");
    try {
      if (p[0] === "$S") {
        if (p.length !== 7) throw new LinhaInvalida(`$S com ${p.length} campos (esperado 7)`);
        const tMs = int(p[1]), ecu = p[2].trim().toUpperCase(), did = hex(p[3].trim(), 4, 4), sinal = p[5].trim(), v = num(p[6]);
        if (!["DME", "ABS", "KOMBI"].includes(ecu) || !sinal) throw new LinhaInvalida(`ECU/sinal inválido: "${ecu}" "${sinal}"`);
        return { tipo: "S", t: tMs / 1000, barramento: "obd", ecu, did, sinal, amostras: [[canalUds(did, sinal), v]] };
      }
      if (p[0] === "$F") {
        if (p.length !== 5) throw new LinhaInvalida(`$F com ${p.length} campos (esperado 5)`);
        const tMs = int(p[1]), canId = hex(p[2].trim(), 1, 8), nId = parseInt(canId, 16);
        if (nId > (canId.length <= 3 ? 0x7ff : 0x1fffffff)) throw new LinhaInvalida(`ID CAN fora do limite: ${canId}`);
        const dlc = int(p[3], 0, 8), dados = p[4].trim();
        if (dados.length !== 2 * dlc) throw new LinhaInvalida(`payload com ${Math.floor(dados.length / 2)} bytes, DLC diz ${dlc}`);
        hex(dados, 0, 16);
        const bytes = new Uint8Array(dlc);
        for (let i = 0; i < dlc; i++) bytes[i] = parseInt(dados.substr(2 * i, 2), 16);
        const amostras = nId === 0x110 && dlc === 8 ? [["acelerador", bytes[5] * 0.49505 - 16.337]] : []; // DBC g310_bus2
        return { tipo: "F", t: tMs / 1000, barramento: nId >= 0x600 ? "obd" : "interno", id: nId, chave: nId.toString(16).toUpperCase(), dlc, bytes, amostras };
      }
      if (p[0] === "$M" && p.length === 8) { // monitor do bico (sem horario do ESP32: 1 linha por segundo)
        const [med, vPino, vEcu] = [num(p[1]), num(p[2]), num(p[3])], [mn, mx, pp, ev] = [int(p[4]), int(p[5]), int(p[6]), int(p[7])];
        return { tipo: "MB", t: null, barramento: "analog", amostras: [["bico_mon_raw_med", med], ["bico_mon_v_pino", vPino], ["bico_mon_v_ecu", vEcu],
          ["bico_mon_raw_min", mn], ["bico_mon_raw_max", mx], ["bico_mon_raw_pp", pp], ["bico_mon_eventos", ev]] };
      }
      if (p[0] === "$M") {
        if (p.length !== 9) throw new LinhaInvalida(`$M com ${p.length} campos (esperado 9, ou 8 no monitor do bico)`);
        const tUs = int(p[1]), vs = num(p[2]), v5 = num(p[3]), pk = num(p[4]), pmin = num(p[5]), pmax = num(p[6]), rpm = num(p[7]), rtt = num(p[8]);
        // rpm = -1 quer dizer "a linha nao tinha rotacao": fica sem dado (NaN), alinhado com as outras colunas
        return { tipo: "M", t: tUs / 1e6, barramento: "analog", amostras: [["map_kpa", pk], ["map_v_sensor", vs], ["map_v_5v", v5], ["map_pmin_kpa", pmin],
          ["map_pmax_kpa", pmax], ["map_rtt_us", rtt], ["map_rpm", rpm >= 0 ? rpm : NaN]] };
      }
      if (p[0] === "$I") {
        if (p.length !== 10) throw new LinhaInvalida(`$I com ${p.length} campos (esperado 10)`);
        const ev = int(p[1]), tUs = int(p[2]), tb = num(p[3]), ta = num(p[4]), per = num(p[5]), duty = num(p[6]), vmax = num(p[7]), vmin = num(p[8]), rpm = num(p[9]);
        return { tipo: "I", t: tUs / 1e6, barramento: "analog", evento: ev, amostras: [["bico_largura_ms", tb], ["bico_periodo_ms", per], ["bico_duty_pct", duty], ["rpm_bico", rpm],
          ["bico_t_alto_ms", ta], ["bico_vmax_v", vmax], ["bico_vmin_v", vmin]] };
      }
      return { ignorada: true };
    } catch (e) {
      if (e instanceof LinhaInvalida) return { erro: `${e.message} <- ${lin.slice(0, 80)}` };
      throw e;
    }
  }

  // ---------------- coletor: junta as amostras por canal, com trechos de relogio ----------------
  function coletor() {
    const series = new Map();   // canal -> { t: [], v: [], barramento }
    const quadros = new Map();  // chave do ID -> { t: [], bytes: [[],...8], n, dlc }
    const semTempo = [];        // linhas sem horario do ESP32: { seg, tPc, amostras, barramento }
    const cont = { linhas: 0, ignoradas: 0, erros: 0, amostras: 0, quadros: 0 };
    const erros = [];
    let seg = null; const segs = [];
    let tPc0 = null, tEsp0 = null;

    function trecho(tEsp, tPc) {
      if (tEsp0 === null) { tEsp0 = tEsp; tPc0 = tPc; }
      if (!seg || tEsp < seg.max - 1) { // o relogio do ESP32 voltou: reinicio
        const ant = seg;
        seg = { off: 0, max: tEsp, offPc: Infinity, porPc: true };
        if (ant) { seg.porPc = tPc !== null && tPc0 !== null; seg.off = seg.porPc ? (tPc - tPc0) - (tEsp - tEsp0) : ant.off + ant.max - tEsp + 1; }
        segs.push(seg);
      }
      if (tEsp > seg.max) seg.max = tEsp;
      if (tPc !== null) seg.offPc = Math.min(seg.offPc, tPc - tEsp);
      return seg;
    }
    function por(canal, t, v, barramento) {
      let s = series.get(canal);
      if (!s) series.set(canal, (s = { t: [], v: [], barramento }));
      s.t.push(t); s.v.push(v); cont.amostras++;
    }
    function registro(r, tPc = null) {
      cont.linhas++;
      if (r.tipo === "MB") { semTempo.push({ seg, tPc, amostras: r.amostras, barramento: r.barramento }); return; }
      const sg = trecho(r.t, tPc), t = r.t + sg.off;
      if (r.tipo === "S") registrarUds(r.amostras[0][0], r.ecu, r.did, r.sinal);
      if (r.tipo === "F") {
        cont.quadros++;
        let q = quadros.get(r.chave);
        if (!q) quadros.set(r.chave, (q = { t: [], bytes: Array.from({ length: 8 }, () => []), n: 0, dlc: r.dlc, barramento: r.barramento }));
        q.t.push(t); q.n++;
        for (let k = 0; k < 8; k++) q.bytes[k].push(k < r.dlc ? r.bytes[k] : NaN);
      }
      for (const [canal, v] of r.amostras) por(canal, t, v, r.barramento);
    }
    function linha(txt, tPc = null) {
      const r = linhaFirmware(txt);
      if (r === null || r.ignorada) { cont.ignoradas++; return; }
      if (r.erro) { cont.erros++; if (erros.length < 5) erros.push(r.erro); return; }
      registro(r, tPc);
    }
    function fechar() {
      const notas = [];
      // linhas sem horario do ESP32 entram pelo horario do PC (precisao de ~1 s)
      if (semTempo.length) {
        let k = 0;
        for (const x of semTempo) {
          const sg = x.seg || segs[0];
          let t;
          if (x.tPc !== null && sg && Number.isFinite(sg.offPc)) t = x.tPc - sg.offPc + sg.off;
          else if (x.tPc !== null) t = x.tPc - (semTempo[0].tPc ?? x.tPc);
          else t = k; // sem nenhum horario: 1 linha por segundo, como o firmware emite
          for (const [canal, v] of x.amostras) por(canal, t, v, x.barramento);
          k++;
        }
        notas.push(`${semTempo.length} linhas do monitor do bico não trazem horário do ESP32: posicionadas pelo horário do PC (~1 s)`);
      }
      // bytes crus do CAN: um canal por byte QUE VARIA no arquivo
      let constantes = 0;
      for (const [chave, q] of quadros) {
        for (let k = 0; k < q.dlc; k++) {
          const b = q.bytes[k];
          if (b.every((x) => x === b[0])) { constantes++; continue; }
          const id = `can_${chave.toLowerCase()}_b${k}`;
          LAV.registrarCanal(id, { rotulo: `CAN 0x${chave}, byte ${k} (bruto)`, unidade: "", fonte: "can", casas: 0, grupo: `CAN BRUTO 0x${chave}`, obs: "Byte cru do quadro (0 a 255), sem decodificação." });
          series.set(id, { t: q.t, v: b, barramento: q.barramento });
        }
      }
      if (quadros.size) notas.push(`${cont.quadros} quadros CAN de ${quadros.size} IDs; ${constantes} bytes constantes não viraram canal`);
      if (segs.length > 1) notas.push(`o relógio do ESP32 reiniciou ${segs.length - 1}× no arquivo: ` + (segs.every((x) => x.porPc)
        ? "os trechos foram alinhados pelo horário do PC" : "sem horário do PC, cada trecho começa 1 s depois do anterior (a duração real da pausa não está no arquivo)"));
      if (cont.erros) notas.push(`${cont.erros} linhas inválidas descartadas (ex.: ${erros[0]})`);
      for (const id of series.keys()) registrarExtra(id);
      const resumoQuadros = [...quadros].map(([chave, q]) => ({ id: chave, n: q.n, dlc: q.dlc, hz: q.n > 1 ? (q.n - 1) / (q.t[q.n - 1] - q.t[0]) : null }));
      return { series, notas, cont, quadros: resumoQuadros };
    }
    return { linha, registro, por, fechar, cont };
  }

  // ---------------- leitores por formato ----------------
  const linhasDe = (texto) => texto.split(/\r?\n/);
  const pcS = (iso) => { const ms = Date.parse(iso); return Number.isFinite(ms) ? ms / 1000 : null; };
  const numOuNaN = (txt) => { const t = (txt ?? "").trim(); return RE_NUM.test(t) ? Number(t) : NaN; };

  const LEITORES = {
    sinais(L) {
      const c = coletor();
      for (let i = 1; i < L.length; i++) { if (!L[i]) continue; const p = L[i].split(","); c.linha(`$S,${p.slice(1).join(",")}`, pcS(p[0])); }
      return c.fechar();
    },
    quadros(L) {
      const c = coletor();
      for (let i = 1; i < L.length; i++) { if (!L[i]) continue; const p = L[i].split(","); c.linha(`$F,${p.slice(1).join(",")}`, pcS(p[0])); }
      return c.fechar();
    },
    bico_linhas(L) {
      const c = coletor();
      for (let i = 1; i < L.length; i++) {
        if (!L[i]) continue;
        const v = L[i].indexOf(",");
        c.linha(L[i].slice(v + 1).trim().replace(/^"|"$/g, ""), pcS(L[i].slice(0, v)));
      }
      return c.fechar();
    },
    serial(L) {
      const c = coletor();
      for (const l of L) { const m = /^\s*(?:\[([^\]]*)\]\s*)?(\$.*)$/.exec(l); if (m) c.linha(m[2], m[1] ? pcS(m[1]) : null); else if (l.trim()) c.cont.ignoradas++; }
      return c.fechar();
    },
    map(L) {
      const c = coletor();
      for (let i = 1; i < L.length; i++) if (L[i]) c.linha(`$M,${L[i]}`);
      return c.fechar();
    },
    bico_onda(L) {
      const c = coletor(), t = [], v = [], raw = [];
      let tAnt = -Infinity, off = 0, reinicios = 0;
      for (let i = 1; i < L.length; i++) {
        if (!L[i]) continue;
        const p = L[i].split(",");
        const tu = numOuNaN(p[1]), r = numOuNaN(p[2]), vv = numOuNaN(p[3]);
        if (Number.isNaN(tu)) { c.cont.erros++; continue; }
        let ts = tu / 1e6 + off;
        if (ts < tAnt - 1) { off += tAnt - ts + 1; ts = tu / 1e6 + off; reinicios++; }
        tAnt = ts; t.push(ts); v.push(vv); raw.push(r); c.cont.linhas++;
      }
      const series = new Map([["bico_onda_v", { t, v, barramento: "analog" }], ["bico_onda_raw", { t: t.slice(), v: raw, barramento: "analog" }]]);
      for (const id of series.keys()) registrarExtra(id);
      const notas = ["forma de onda gravada só nos eventos escolhidos pelo visor: entre um evento e outro não há amostras (a linha quebra)"];
      if (reinicios) notas.push(`o relógio voltou ${reinicios}× (lacuna de duração desconhecida, mostrada como 1 s)`);
      return { series, notas, cont: c.cont, quadros: [] };
    },
    bico_eventos(L) { return eventosBico(L, { n: 0, tsub: 1, l90: 2, l50: 3, tdesc: 4, per: 5, vbase: 6, vfundo: 7, vplato: 8, vfly: 9, rpm: 10, perda: 11 }); },
    bico_planilha(L) {
      const r = eventosBico(L, { n: 0, tsub: 1, l50: 2, per: 3, rpm: 4, duty: 5, vbase: 6, vplato: 7, l90: 8, tdesc: 9 });
      r.notas.push("colunas de resumo da planilha (fórmulas) ignoradas");
      return r;
    },
    grade(L) {
      const cab = L[0].split(",").map((x) => x.trim());
      const iT = cab.indexOf("tempo_s"), cols = [];
      cab.forEach((nome, k) => {
        if (nome === "tempo_s" || nome === "t_ms" || nome.startsWith("idade_")) return;
        const sinal = SINAL_DE_NOME[nome], did = sinal ? didDoSinal(sinal) : null;
        const canal = sinal && (LAV.CAN?.sinalParaCanal?.[sinal] || did) ? canalUds(did || "", sinal) : `grade_${nome}`;
        if (!LAV.variavel[canal]) LAV.registrarCanal(canal, { rotulo: ROTULOS[nome] || nome, unidade: unidadeDoNome(nome), fonte: "uds", grupo: "UDS (REGISTRO)", obs: `Coluna "${nome}" da grade do capture_log.py${sinal ? ` (sinal ${sinal})` : ""}.` });
        cols.push({ k, canal, kIdade: cab.indexOf(`idade_${nome}`), t: [], v: [] });
      });
      const c = coletor();
      // A grade repete o ultimo valor ate chegar outro; a coluna idade_ diz ha quantos ms o valor
      // foi LIDO. Instante da leitura = instante da linha - idade. So entra a amostra cujo instante
      // de leitura mudou (medida nova); o valor repetido pela grade fica de fora.
      let repetidos = 0, semIdade = 0;
      for (let i = 1; i < L.length; i++) {
        if (!L[i]) continue;
        const p = L[i].split(","), t = numOuNaN(p[iT]);
        if (Number.isNaN(t)) { c.cont.erros++; continue; }
        c.cont.linhas++;
        for (const col of cols) {
          const v = numOuNaN(p[col.k]);
          if (Number.isNaN(v)) continue;
          const idade = col.kIdade >= 0 ? numOuNaN(p[col.kIdade]) : NaN;
          if (Number.isNaN(idade)) { semIdade++; col.t.push(t); col.v.push(v); c.cont.amostras++; continue; }
          const lido = Math.round(t * 1000 - idade); // ms
          if (lido === col.lido) { repetidos++; continue; }
          col.lido = lido; col.t.push(lido / 1000); col.v.push(v); c.cont.amostras++;
        }
      }
      const series = new Map(cols.filter((x) => x.v.length).map((x) => [x.canal, { t: x.t, v: x.v, barramento: "obd" }]));
      const notas = [`grade do capture_log.py: ${repetidos} valores repetidos pela grade ficaram de fora (só entram as amostras novas, no instante da leitura). Duas leituras dentro do mesmo passo da grade aparecem como uma só: o registro fiel é o arquivo _sinais.csv da mesma captura`];
      if (semIdade) notas.push(`${semIdade} valores sem coluna de idade entraram no instante da linha da grade`);
      return { series, cont: c.cont, quadros: [], notas };
    },
  };

  // eventos do bico (visor.py / planilha): uma linha por injecao, sem horario absoluto.
  // tempo = soma dos periodos (calculado); a primeira linha e o instante 0.
  function eventosBico(L, K) {
    const c = coletor();
    const mapa = [["l50", "bico_largura_ms"], ["l90", "bico_larg90_ms"], ["per", "bico_periodo_ms"], ["rpm", "rpm_bico"], ["duty", "bico_duty_pct"], ["tsub", "bico_t_subida_us"],
      ["tdesc", "bico_t_descida_us"], ["vbase", "bico_v_base_v"], ["vfundo", "bico_v_fundo_v"], ["vplato", "bico_v_plato_v"], ["vfly", "bico_v_fly_v"], ["n", "bico_evento_n"]];
    let t = 0, primeira = true, perdas = 0;
    for (let i = 1; i < L.length; i++) {
      if (!L[i]) continue;
      const p = L[i].split(",");
      if (Number.isNaN(numOuNaN(p[K.n]))) { c.cont.erros++; continue; }
      const per = numOuNaN(p[K.per]);
      if (!primeira && per > 0) t += per / 1000;
      primeira = false; c.cont.linhas++;
      for (const [campo, canal] of mapa) {
        if (K[campo] === undefined) continue;
        c.por(canal, t, numOuNaN(p[K[campo]]), "analog"); // celula vazia = sem dado (NaN), na mesma linha das outras
      }
      if (K.perda !== undefined) { const sim = (p[K.perda] || "").trim().toUpperCase() === "SIM"; if (sim) perdas++; c.por("bico_perda", t, sim ? 1 : 0, "analog"); }
    }
    const r = c.fechar();
    r.notas.push("o arquivo não traz horário absoluto: o tempo é a soma dos períodos entre injeções (calculado); para ver por evento, use o eixo X = canal “Bico: número do evento”");
    if (perdas) r.notas.push(`${perdas} eventos marcados com perda de amostra no ADC (canal “Bico: evento com perda”)`);
    return r;
  }

  const CABECALHOS = [
    ["sinais", /^ts_pc_iso,t_ms,ecu,did,tabela,sinal,valor$/],
    ["quadros", /^ts_pc_iso,t_ms,can_id,dlc,bytes$/],
    ["bico_linhas", /^ts_pc_iso,linha$/],
    ["grade", /^tempo_s,t_ms(,|$)/],
    ["map", /^t_us,v_sensor,v_5v,p_media_kpa,p_min_kpa,p_max_kpa,rpm,rtt_us$/],
    ["bico_eventos", /^n,t_subida_us,larg_90_ms,larg_50_ms,t_descida_us,periodo_ms,v_base,v_fundo,v_plato,v_fly,rpm,perda$/],
    ["bico_onda", /^evento,t_abs_us,raw,v_bico$/],
    ["bico_planilha", /^n,t_subida_us,larg_50_ms,periodo_ms,rpm,ciclo_util_pct,/],
  ];
  const NOMES_FORMATO = { sinais: "sinais UDS (formato longo)", quadros: "quadros CAN crus", bico_linhas: "linhas do bico ($I/$M)", grade: "grade de 10 Hz (capture_log.py)",
    map: "sensor MAP", bico_eventos: "eventos do bico (visor)", bico_onda: "forma de onda do bico (visor)", bico_planilha: "eventos do bico (planilha)",
    serial: "captura crua da serial", lucas: "CSV do rustfied (Lucas)" };

  function detectar(texto) {
    const fim = texto.indexOf("\n");
    const cab = (fim < 0 ? texto : texto.slice(0, fim)).replace(/^﻿/, "").trim().toLowerCase().replace(/\s*,\s*/g, ",");
    for (const [f, re] of CABECALHOS) if (re.test(cab)) return f;
    if (/(^|\n)\s*(\[[^\]]*\]\s*)?\$[SFMI],/.test(texto.slice(0, 20000))) return "serial";
    return "lucas";
  }

  // texto de um arquivo -> { formato, series: Map(canal -> {t, v, barramento}), notas, cont, quadros }
  function ler(texto) {
    const formato = detectar(texto);
    if (formato === "lucas") return { formato };
    const r = LEITORES[formato](linhasDe(texto.replace(/^﻿/, "")));
    return { formato, ...r };
  }

  return { detectar, ler, linhaFirmware, NOMES_FORMATO, NOMES_PT, EXTRA };
})();
