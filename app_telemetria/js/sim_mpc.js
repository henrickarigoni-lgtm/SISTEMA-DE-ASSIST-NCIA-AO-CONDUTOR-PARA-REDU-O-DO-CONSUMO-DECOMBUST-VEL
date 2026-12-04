// =====================================================================================
// SIMULADOR DE MPC (NAO e o MPC do TCC). Gera recomendacoes de velocidade e frenagem ao longo
// do tracado ativo, para testar a voz e as regras de seguranca de ponta a ponta.
//
// Perfil de velocidade (modelo de ponto material, classico de "minimum lap time" simplificado):
//   1. tracado reamostrado a cada DS metros (coordenadas locais em metros)
//   2. curvatura k pelo circulo que passa por 3 pontos (i-J, i, i+J), suavizada
//   3. v_curva = min(vMax, sqrt(aLat / k))            limite de aceleracao lateral
//   4. passada de tras p/ frente: v[i] <= sqrt(v[i+1]^2 + 2 aFreio ds)   (frenagem)
//      passada de frente p/ tras: v[i] <= sqrt(v[i-1]^2 + 2 aAcel ds)   (aceleracao)
//   5. zonas de frenagem = trechos onde a passada de frenagem reduziu a velocidade
// 30 pontos igualmente espacados viram mensagens: perto de uma zona de frenagem -> "Freie em X m";
// senao -> velocidade-alvo ("Acelere ate N" / "Reduza para N" / "Velocidade N").
// O "piloto simulado" segue o alvo com atraso de reacao e aceleracao limitada.
// =====================================================================================
"use strict";

LAV.simMPC = (() => {
  const PADRAO = { vMax_kmh: 50, aLat: 2.5, aFreio: 2.0, aAcel: 1.5, nPontos: 30, avisoFreio_m: 80, reacao_s: 0.8, fator: 1 };
  const p = { ...PADRAO, ...LAV.prefs.ler("simmpc.cfg", {}) };
  const DS = 5, J = 3; // reamostragem (m) e meia-janela da curvatura (pontos)
  let perfil = null, estado = null, timer = null;
  const ouvintes = [];
  const avisar = () => ouvintes.forEach((f) => f());

  // lat/lon -> metros locais
  function paraMetros(pontos) {
    const [la0, lo0] = pontos[0], k = Math.PI / 180, R = 6371000;
    return pontos.map(([la, lo]) => [(lo - lo0) * k * R * Math.cos(la0 * k), (la - la0) * k * R]);
  }
  function reamostrar(xy) {
    const out = [xy[0]];
    let resto = 0;
    for (let i = 1; i < xy.length; i++) {
      const [x0, y0] = xy[i - 1], [x1, y1] = xy[i];
      const seg = Math.hypot(x1 - x0, y1 - y0);
      let d = DS - resto;
      while (d <= seg) { const t = d / seg; out.push([x0 + (x1 - x0) * t, y0 + (y1 - y0) * t]); d += DS; }
      resto = seg - (d - DS);
    }
    return out;
  }
  function curvatura(a, b, c) { // 1/raio do circulo por 3 pontos
    const ab = Math.hypot(b[0] - a[0], b[1] - a[1]), bc = Math.hypot(c[0] - b[0], c[1] - b[1]), ca = Math.hypot(a[0] - c[0], a[1] - c[1]);
    const area2 = Math.abs((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]));
    return ab && bc && ca ? (2 * area2) / (ab * bc * ca) : 0;
  }

  // guardar = false: so calcula e devolve (o simulador de entradas nao mexe no perfil em uso)
  function calcularPerfil(tracado, guardar = true) {
    if (!tracado?.pontos || tracado.pontos.length < 3) throw new Error("traçado ativo sem pontos suficientes");
    const xy = reamostrar(paraMetros(tracado.pontos));
    const n = xy.length, vMax = p.vMax_kmh / 3.6;
    const kBruta = xy.map((_, i) => (i < J || i >= n - J ? 0 : curvatura(xy[i - J], xy[i], xy[i + J])));
    const k = kBruta.map((_, i) => { let s = 0, c = 0; for (let j = i - 2; j <= i + 2; j++) if (j >= 0 && j < n) { s += kBruta[j]; c++; } return s / c; });
    const vCurva = k.map((ki) => Math.min(vMax, ki > 1e-6 ? Math.sqrt(p.aLat / ki) : vMax));
    const v = vCurva.slice();
    v[0] = Math.min(v[0], 15 / 3.6); // sai do campus devagar
    for (let i = n - 2; i >= 0; i--) v[i] = Math.min(v[i], Math.sqrt(v[i + 1] ** 2 + 2 * p.aFreio * DS));
    const freando = v.map((vi, i) => i < n - 1 && vi > v[i + 1] + 1e-3); // velocidade cai a frente
    for (let i = 1; i < n; i++) v[i] = Math.min(v[i], Math.sqrt(v[i - 1] ** 2 + 2 * p.aAcel * DS));
    // inicio de cada zona de frenagem (onde comeca a queda) e a velocidade no fim dela
    const zonas = [];
    for (let i = 1; i < n; i++) if (freando[i] && !freando[i - 1]) {
      let j = i; while (j < n - 1 && freando[j]) j++;
      if ((v[i] - v[j]) * 3.6 >= 5) zonas.push({ s: i * DS, sFim: j * DS, vIni: v[i] * 3.6, vFim: v[j] * 3.6 });
    }
    const L = (n - 1) * DS;
    const pontos = [];
    for (let q = 0; q < p.nPontos; q++) {
      const s = ((q + 0.5) * L) / p.nPontos, i = Math.min(n - 1, Math.round(s / DS));
      const zona = zonas.find((z) => z.s >= s && z.s - s <= p.avisoFreio_m);
      const alvo = v[Math.min(n - 1, i + 6)] * 3.6; // alvo ~30 m a frente
      let msg;
      if (zona) msg = { acao: "frear_em", distancia_m: zona.s - s, prioridade: zona.s - s < 40 ? 1 : 2, zona: zonas.indexOf(zona) };
      else if (alvo > v[i] * 3.6 + 4) msg = { acao: "acelerar_ate", valor: alvo };
      else if (alvo < v[i] * 3.6 - 4) msg = { acao: "reduzir_para", valor: alvo };
      else msg = { acao: "velocidade_alvo", valor: alvo };
      pontos.push({ n: q + 1, s, vAlvo: alvo, raio: k[i] > 1e-6 ? 1 / k[i] : Infinity, msg, status: "pendente", motivo: "" });
    }
    const novo = { L, ds: DS, s: v.map((_, i) => i * DS), v, vCurva, k, zonas, pontos, tracado: tracado.nome };
    if (guardar) perfil = novo;
    return novo;
  }

  // ---------- simulacao no tempo ----------
  function iniciar(tracado) {
    parar();
    calcularPerfil(tracado);
    perfil.pontos.forEach((q) => { q.status = "pendente"; q.motivo = ""; });
    estado = { t: 0, s: 0, v: 15 / 3.6, prox: 0, rastroS: [], rastroV: [], fila: [] };
    // avanca pelo TEMPO REAL decorrido (o navegador desacelera temporizadores de aba em segundo
    // plano para ~1/s: contar 0,1 s por disparo deixava a volta 10x mais lenta)
    const DT = 0.1;
    let ultimo = performance.now(), sobra = 0;
    timer = setInterval(() => {
      const agora = performance.now();
      sobra += Math.min(5, (agora - ultimo) / 1000) * p.fator;
      ultimo = agora;
      while (sobra >= DT && timer) { passo(DT); sobra -= DT; }
      avisar();
    }, DT * 1000);
    avisar();
  }
  function alvoEm(s) { const i = Math.min(perfil.v.length - 1, Math.max(0, Math.round(s / DS))); return perfil.v[i]; }
  function passo(dt) {
    const e = estado;
    if (!e) return;
    e.t += dt;
    // piloto simulado: reage ao perfil com atraso (olha onde estava ha "reacao_s") e aceleracao limitada
    const alvo = alvoEm(e.s + e.v * p.reacao_s);
    const a = Math.max(-p.aFreio * 1.2, Math.min(p.aAcel, (alvo - e.v) / 0.8));
    e.v = Math.max(1, e.v + a * dt);
    e.s += e.v * dt;
    e.rastroS.push(e.s); e.rastroV.push(e.v * 3.6);
    while (e.prox < perfil.pontos.length && e.s >= perfil.pontos[e.prox].s) {
      const q = perfil.pontos[e.prox++];
      const item = LAV.orientacao.recomendarMPC({ ...q.msg, confianca: 0.85, simulado: true, ponto: q.n }, "simulador de MPC");
      q.item = item;
    }
    for (const q of perfil.pontos) if (q.item) { q.status = q.item.status; q.motivo = q.item.motivo; q.texto = q.item.texto; }
    if (e.s >= perfil.L) parar(true);
  }
  function parar(fim = false) { clearInterval(timer); timer = null; if (estado) estado.fim = fim; avisar(); }

  return {
    p, PADRAO, calcularPerfil, iniciar, parar,
    perfil: () => perfil, estado: () => estado, rodando: () => !!timer,
    salvar: () => LAV.prefs.salvar("simmpc.cfg", p),
    aoMudar: (f) => ouvintes.push(f),
    geometria: { DS, J, paraMetros, reamostrar, curvatura }, // usado pelo simulador de entradas (LAV.simulador)
    __passo: passo, // testes
  };
})();
