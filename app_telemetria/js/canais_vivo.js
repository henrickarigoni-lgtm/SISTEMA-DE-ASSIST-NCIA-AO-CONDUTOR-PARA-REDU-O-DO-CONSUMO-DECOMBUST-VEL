// =====================================================================================
// CANAIS AO VIVO POR FONTE.
//
// 1) PROVENIENCIA: cada canal guarda UMA SERIE POR FONTE (ex.: rpm_motor de "esp32/obd real"
//    e de "esp32/interno simulado" ficam separados, nunca misturados). ultimo()/serie()
//    escolhem a fonte: REAL e recente tem prioridade; senao, a que chegou por ultimo.
//
// 2) HORARIO DA ORIGEM: a ponte manda "amostras": {id: [[t_ms_origem, valor], ...]} com o
//    relogio do ESP32 (ms desde o boot). Conversao para o relogio do app (s desde a abertura):
//       t_app = t_ms / 1000 + offset
//       offset = menor (t_chegada - t_ms/1000) ja observado naquele relogio = latencia minima.
//    Um lote atrasado fica no instante em que foi MEDIDO, nao no de chegada. Se o ESP32
//    reiniciar (t_ms volta > 5 s) ou o offset ficar > 5 s defasado, o offset e refeito.
//    Amostra fora de ordem e inserida no lugar certo (contada em "atrasadas").
//    Sensores do Pi (rustfied) nao mandam horario de medicao: usam o horario de chegada.
//
// 3) DADO VELHO: canal sem dado novo ha mais de LIMITE_S some (ultimo() -> null), para
//    graficos/listas nao mostrarem dado antigo como se fosse atual.
//
//   LAV.vivo.ultimo(id)          -> { v, idade_s, fonte, simulado, nFontes } ou null
//   LAV.vivo.serie(id, ultimosMs) -> { xs (s, relogio do app), ys, fonte }
//   LAV.vivo.fontesDe(id)        -> [{ chave, fonte, simulado, n, idade_s, atrasadas }]
// =====================================================================================
"use strict";

LAV.vivo = (() => {
  const CAP = 3000;
  const VELHO_S = 2;      // sem dado novo ha mais que isso: fonte "parada"
  const LIMITE_S = 300;   // sem dado novo ha mais que isso: canal some
  const REINICIO_MS = 5000;
  const relogio = { agora: () => performance.now() }; // trocavel nos testes
  let t0 = relogio.agora();
  const agoraS = () => (relogio.agora() - t0) / 1000;

  const canais = {};      // id -> Map(chave -> serie)
  const relogios = {};    // chave do relogio de origem -> { offset, ultimoTms }
  const tDados = new LAV.BufferCircular(CAP); // instante (s) de cada amostra de LAV.dados
  const barramentos = {};
  const ouvintes = [];
  let versao = 0;

  function canalDinamico(id, rotulo, unidade) {
    if (LAV.variavel[id]) return;
    LAV.registrarCanal(id, { rotulo, unidade, fonte: "uds", taxa: "polling", obs: "Canal criado ao chegar da ponte do ESP32." });
  }

  // relogio da origem -> relogio do app
  function conversor(chaveRel, tMsMsg) {
    const chegada = agoraS();
    if (!Number.isFinite(tMsMsg)) return () => chegada; // mensagem sem horario: usa a chegada
    const r = (relogios[chaveRel] ||= { offset: null, ultimoTms: -Infinity });
    const cand = chegada - tMsMsg / 1000;
    if (r.offset === null || tMsMsg < r.ultimoTms - REINICIO_MS || cand - r.offset > REINICIO_MS / 1000) r.offset = cand;
    else r.offset = Math.min(r.offset, cand);
    r.ultimoTms = Math.max(r.ultimoTms, tMsMsg);
    return (tMs) => (Number.isFinite(tMs) ? tMs / 1000 + r.offset : chegada);
  }

  function inserir(s, t, v) {
    const n = s.t.length;
    if (!n || t >= s.t[n - 1]) { s.t.push(t); s.v.push(v); }
    else { // fora de ordem: busca a posicao a partir do fim (normalmente perto)
      let i = n - 1;
      while (i > 0 && s.t[i - 1] > t) i--;
      s.t.splice(i, 0, t); s.v.splice(i, 0, v); s.atrasadas++;
    }
    if (s.t.length > CAP + 200) { s.t.splice(0, s.t.length - CAP); s.v.splice(0, s.v.length - CAP); }
  }

  function receberEsp32(m) {
    const bar = m.barramento || "?", sim = !!m.simulado;
    const pre = m.fonte === "pi_lote" ? "pi" : "esp32"; // 02/12: lotes do rustfied (horario epoch de cada amostra)
    const chave = `${pre}/${bar}${sim ? "/sim" : ""}`;
    const b = (barramentos[bar] ||= { msgs: 0, ids: {}, ultimo: 0, simulado: false, quadros: 0, quadrosSeg: 0 });
    b.msgs++; b.ultimo = relogio.agora(); b.simulado = sim;
    for (const [id, n] of Object.entries(m.quadros || {})) { (b.ids[id] ||= { n: 0, hz: 0 }).n += n; b.quadros += n; }
    const tApp = conversor(chave, LAV.numero(m.t_ms) ?? NaN);
    // formato novo: amostras com horario; formato antigo: so o ultimo valor (horario do lote)
    const amostras = m.amostras || Object.fromEntries(Object.entries(m.canais || {}).map(([id, v]) => [id, [[m.t_ms, v]]]));
    for (const [id, lista] of Object.entries(amostras)) {
      if (!Array.isArray(lista)) continue;
      for (const par of lista) {
        const x = LAV.numero(par?.[1]);
        if (x === null) continue; // sem dado = nao entra (nada de -99, nada de NaN)
        canalDinamico(id, m.rotulos?.[id], m.unidades?.[id]);
        const fontes = (canais[id] ||= new Map());
        if (!fontes.has(chave)) fontes.set(chave, { chave, fonte: `${pre}/${bar}`, simulado: sim, t: [], v: [], tUlt: 0, atrasadas: 0 });
        const s = fontes.get(chave);
        inserir(s, tApp(LAV.numero(par[0]) ?? NaN), x);
        s.tUlt = relogio.agora();
      }
    }
    versao++;
    ouvintes.forEach((f) => f(m));
  }

  let quadrosAnt = {};
  setInterval(() => {
    for (const [nome, b] of Object.entries(barramentos)) {
      for (const [id, x] of Object.entries(b.ids)) { const k = `${nome}:${id}`; x.hz = x.n - (quadrosAnt[k] || 0); quadrosAnt[k] = x.n; }
      b.quadrosSeg = b.quadros - (quadrosAnt[nome] || 0); quadrosAnt[nome] = b.quadros;
    }
  }, 1000);

  LAV.conexao.aoReceberBruto((m) => {
    if (m && (m.fonte === "esp32" || m.fonte === "pi_lote")) { receberEsp32(m); return true; }
    if (m && m.tipo) return true; // mensagens de controle (ex.: can_config) nao sao dados
    tDados.push(agoraS());
    return false; // segue para LAV.dados
  });

  // fonte escolhida: real e recente primeiro; senao a mais recente
  function escolher(id) {
    const fontes = canais[id];
    if (!fontes || !fontes.size) return null;
    const agora = relogio.agora();
    let melhor = null;
    for (const s of fontes.values()) {
      if (!s.v.length) continue;
      const fresca = (agora - s.tUlt) / 1000 <= VELHO_S;
      const nota = (fresca && !s.simulado ? 2 : 0) + (fresca ? 1 : 0);
      if (!melhor || nota > melhor.nota || (nota === melhor.nota && s.tUlt > melhor.s.tUlt)) melhor = { s, nota };
    }
    return melhor?.s || null;
  }

  function idadePi() { return tDados.n ? agoraS() - tDados.ultimo() : Infinity; }

  return {
    versao: () => versao + LAV.dados.versao,
    barramentos, relogio, LIMITE_S, VELHO_S,
    reiniciarRelogio() { t0 = relogio.agora(); },
    aoReceberEsp32: (f) => ouvintes.push(f),
    ids: () => Object.keys(canais),
    receberEsp32,
    ultimo(id) {
      const s = escolher(id);
      if (s) {
        const idade = (relogio.agora() - s.tUlt) / 1000;
        return idade > LIMITE_S ? null : { v: s.v[s.v.length - 1], t: s.t[s.t.length - 1], idade_s: idade, fonte: s.fonte, simulado: s.simulado, nFontes: canais[id].size };
      }
      const v = LAV.dados.ultimo(id);
      const idade = idadePi();
      return v === null || idade > LIMITE_S ? null : { v, t: tDados.ultimo(), idade_s: idade, fonte: "pi", simulado: !!LAV.conexao.DEMO, nFontes: 1 };
    },
    fontesDe(id) {
      return [...(canais[id]?.values() || [])].map((s) => ({ chave: s.chave, fonte: s.fonte, simulado: s.simulado, n: s.v.length, idade_s: (relogio.agora() - s.tUlt) / 1000, atrasadas: s.atrasadas }));
    },
    serie(id, ultimosMs = 60000) {
      const s = escolher(id);
      let xs, ys, fonte;
      if (s) { xs = Float64Array.from(s.t); ys = Float64Array.from(s.v); fonte = s.chave; }
      else {
        const n = Math.min(tDados.n, LAV.dados.tamanho());
        xs = tDados.ultimas(n); ys = LAV.dados.janela([id], n).series[id] || new Float64Array(0); fonte = "pi";
      }
      const i = LAV.Plot.indice(xs, agoraS() - ultimosMs / 1000);
      return { xs: xs.subarray(i), ys: ys.subarray(i), fonte };
    },
    agoraS,
  };
})();
