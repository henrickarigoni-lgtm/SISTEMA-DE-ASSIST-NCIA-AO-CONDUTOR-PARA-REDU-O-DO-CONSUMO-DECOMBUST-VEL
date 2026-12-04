// =====================================================================================
// REPLAY DE ENSAIO: toca uma sessao (CSV, registro do ESP32, captura ou cenario simulado) como
// se estivesse chegando ao vivo. Todas as telas que usam LAV.conexao / LAV.dados / LAV.vivo veem
// o replay sem mudar nada.
//
// A sessao pode ter dois tipos de canal, e cada um entra pelo MESMO caminho do dado real:
//   - canais da base (sensores do Pi): a amostra i vira uma mensagem no formato do rustfied
//     ({veloc, lat, ...}), entregue no instante t[i] / velocidade;
//   - canais com barramento (ESP32: obd, interno, analog) ou com horario proprio (s.tCanal):
//     viram mensagens no formato da ponte ({fonte: "esp32", barramento, amostras: {canal:
//     [[t_ms, valor], ...]}}). Cada amostra leva o SEU horario; nada e reamostrado.
// - SEMPRE SIMULADO: as mensagens levam {replay: true, simulado: true}; enquanto toca,
//   LAV.conexao.DEMO fica true (selo SIMULADO) e as mensagens reais do socket sao ignoradas
//   (contadas). Nada e gravado nem enviado ao backend.
// - Amostra ausente (NaN/null) nao e enviada: o canal fica sem valor naquele instante.
// - O simulador de falhas (LAV.falhas), se carregado, transforma as mensagens antes de entregar.
//
//   LAV.replay.iniciar(sessao, {velocidade, laco})   LAV.replay.pausar() / continuar()
//   LAV.replay.parar()   LAV.replay.buscar(t_s)   LAV.replay.velocidade(x)
//   LAV.replay.estado() -> {ativo, pausado, nome, t, duracao, i, n, velocidade, laco, enviadas, amostras}
// =====================================================================================
"use strict";

LAV.replay = (() => {
  const PASSO_MS = 50;
  const VELOCIDADES = [0.25, 0.5, 1, 2, 4, 8];
  const ouvintes = [];
  let r = null;        // replay em curso
  let timer = null;

  function avisar() { const e = estado(); ouvintes.forEach((f) => { try { f(e); } catch (x) { console.error(x); } }); }

  // horario "hh:mm:ss" da amostra, se a sessao tem hora de inicio (ms desde 0h)
  function horario(s, t) {
    if (s.horaInicio === null || s.horaInicio === undefined) return undefined;
    const ms = Math.round(s.horaInicio + t * 1000) % 86400000;
    const p = (x) => String(Math.floor(x)).padStart(2, "0");
    return `${p(ms / 3600000)}:${p((ms / 60000) % 60)}:${p((ms / 1000) % 60)}`;
  }

  // separa os canais da sessao: linha (formato do rustfied) x ESP32 (formato da ponte)
  function preparar(s) {
    const linha = [], esp = [];
    for (const id of Object.keys(s.canais)) {
      const proprio = s.tCanal?.[id], bar = s.barramento?.[id];
      if (bar || proprio) esp.push({ id, bar: bar || "captura", t: proprio || s.t, v: s.canais[id], i: 0 });
      else linha.push(id);
    }
    return { linha, esp };
  }

  function quadro(s, i) {
    const m = { id: i, replay: true, simulado: true, t_replay: s.t[i] };
    const h = horario(s, s.t[i]);
    if (h) m.Horario = h;
    for (const id of r.linha) {
      const v = s.canais[id][i];
      if (v !== null && v !== undefined && Number.isFinite(v)) m[id] = v;
    }
    return m;
  }

  function entregar(m) {
    const saida = LAV.falhas ? LAV.falhas.aplicar(m, m.t_replay) : [m];
    for (const q of saida) { LAV.conexao.injetar(q); r.enviadas++; }
  }

  // Horario de origem enviado com cada amostra do ESP32: o instante REAL (ms desde o inicio do
  // replay) em que ela vence. Assim o relogio de origem anda junto com o de chegada em qualquer
  // velocidade, e pausa/busca/laco nao parecem "reinicio do ESP32" para o LAV.vivo.
  function ancorar() { r.ancora = { t: r.t, ms: performance.now() - r.inicioMs }; }
  const tOrigemMs = (tSessao) => r.ancora.ms + ((tSessao - r.ancora.t) / r.vel) * 1000;

  function entregarEsp() {
    const lotes = {};
    for (const c of r.esp) {
      while (c.i < c.t.length && c.t[c.i] <= r.t) {
        const x = c.v[c.i], t = c.t[c.i]; c.i++;
        if (x === null || x === undefined || !Number.isFinite(x)) continue;
        const l = (lotes[c.bar] ||= { amostras: {}, t_ms: -Infinity });
        const tm = Math.round(tOrigemMs(t) * 1000) / 1000;
        (l.amostras[c.id] ||= []).push([tm, x]);
        if (tm > l.t_ms) l.t_ms = tm;
        r.amostras++;
      }
    }
    for (const [bar, l] of Object.entries(lotes)) {
      entregar({ fonte: "esp32", barramento: bar, simulado: true, replay: true, t_ms: l.t_ms, relogio: "replay_ms", amostras: l.amostras,
        canais: Object.fromEntries(Object.entries(l.amostras).map(([id, a]) => [id, a[a.length - 1][1]])), t_replay: r.t });
    }
  }
  const espNoFim = () => r.esp.every((c) => c.i >= c.t.length);

  // avanca o relogio virtual pelo tempo real decorrido e entrega as amostras vencidas
  function tick() {
    if (!r || r.pausado) return;
    const agora = performance.now();
    r.t += ((agora - r.ultimoMs) / 1000) * r.vel;
    r.ultimoMs = agora;
    const s = r.s;
    if (r.linha.length) while (r.i < s.n && s.t[r.i] <= r.t) { entregar(quadro(s, r.i++)); r.amostras += r.linha.length; }
    else while (r.i < s.n && s.t[r.i] <= r.t) r.i++;
    if (r.esp.length) entregarEsp();
    if (LAV.falhas) LAV.falhas.liberar(r.t).forEach((q) => { LAV.conexao.injetar(q); r.enviadas++; });
    if (r.i >= s.n && espNoFim()) {
      if (r.laco && s.n > 1) { r.i = 0; r.t = 0; r.esp.forEach((c) => (c.i = 0)); r.voltas++; ancorar(); LAV.falhas?.reiniciar(); }
      else { r.pausado = true; r.fim = true; }
    }
    avisar();
  }

  function iniciar(sessao, { velocidade = 1, laco = false } = {}) {
    if (!sessao || !sessao.n || !sessao.t) throw new Error("sessao vazia");
    parar(false);
    r = { s: sessao, i: 0, t: 0, vel: velocidade, laco, pausado: false, fim: false, voltas: 0, enviadas: 0, amostras: 0,
      ultimoMs: performance.now(), inicioMs: performance.now() };
    Object.assign(r, preparar(sessao));
    ancorar();
    LAV.falhas?.reiniciar();
    LAV.conexao.definirInjetor(`Replay: ${sessao.nome}`);
    timer = setInterval(tick, PASSO_MS);
    avisar();
    return estado();
  }

  function parar(avisarOuvintes = true) {
    if (timer !== null) { clearInterval(timer); timer = null; }
    if (r) { r = null; LAV.falhas?.reiniciar(); LAV.conexao.definirInjetor(null); }
    if (avisarOuvintes) avisar();
  }

  function estado() {
    if (!r) return { ativo: false };
    return { ativo: true, pausado: r.pausado, fim: r.fim, nome: r.s.nome, t: r.t, duracao: r.s.duracao ?? r.s.t[r.s.n - 1],
      i: r.i, n: r.s.n, velocidade: r.vel, laco: r.laco, voltas: r.voltas, enviadas: r.enviadas, amostras: r.amostras };
  }

  return {
    VELOCIDADES, iniciar, parar, estado, tick,
    sessao: () => (r ? r.s : null),
    aoMudar: (f) => ouvintes.push(f),
    pausar() { if (r) { r.pausado = true; avisar(); } },
    continuar() {
      if (!r) return;
      if (r.fim) { r.i = 0; r.t = 0; r.esp.forEach((c) => (c.i = 0)); r.fim = false; LAV.falhas?.reiniciar(); }
      r.pausado = false; r.ultimoMs = performance.now(); ancorar(); avisar();
    },
    // pula para t_s sem entregar o trecho pulado (o grafico ao vivo mostra a quebra)
    buscar(tS) {
      if (!r) return;
      const s = r.s;
      const fimT = Math.max(s.t[s.n - 1], s.duracao ?? 0);
      r.t = Math.max(0, Math.min(tS, fimT));
      const idx = (xs) => { let lo = 0, hi = xs.length; while (lo < hi) { const m = (lo + hi) >> 1; if (xs[m] < r.t) lo = m + 1; else hi = m; } return lo; };
      r.i = idx(s.t);
      r.esp.forEach((c) => (c.i = idx(c.t)));
      r.fim = false; r.ultimoMs = performance.now(); ancorar(); LAV.falhas?.reiniciar(); avisar();
    },
    velocidade(x) { if (r && x > 0) { ancorar(); r.vel = x; avisar(); } },
    laco(b) { if (r) { r.laco = !!b; avisar(); } },
  };
})();
