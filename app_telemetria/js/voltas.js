// =====================================================================================
// DIVISAO EM VOLTAS por GPS: uma volta termina cada vez que a moto passa pelo ponto de
// largada/chegada (circulo de raio_m em volta dele).
//
// - Ponto padrao: primeira posicao GPS valida da sessao (ou {lat0, lon0} informado).
// - Uma passagem = entrar no circulo depois de ter saido para alem de 2 x raio_m. O instante
//   da passagem e a amostra MAIS PERTO do ponto enquanto esta dentro (nao a da entrada).
// - Volta com menos de minVolta_s e descartada (ex.: GPS pulando na largada).
// - Sem GPS valido: devolve voltas vazias e o motivo (nada e inventado).
//
//   LAV.voltas.dividir(sessao, {lat0, lon0, raio_m, minVolta_s})
//     -> { ponto, raio_m, passagens:[i], voltas:[{n,i0,i1,t0,t1,duracao_s,dist_m}], melhor, motivo }
//   LAV.voltas.recortar(sessao, volta) -> nova sessao so com aquela volta (t recomeca em 0)
// =====================================================================================
"use strict";

LAV.voltas = (() => {
  const valido = (la, lo) => Number.isFinite(la) && Number.isFinite(lo) && !(la === 0 && lo === 0)
    && Math.abs(la) <= 90 && Math.abs(lo) <= 180;

  function dividir(s, { lat0, lon0, raio_m = 20, minVolta_s = 20 } = {}) {
    const lat = s?.canais?.lat, lon = s?.canais?.long;
    const vazio = (motivo) => ({ ponto: null, raio_m, passagens: [], voltas: [], melhor: null, motivo });
    if (!lat || !lon) return vazio("sessão sem latitude/longitude");
    const hav = LAV.sessoes.haversine;
    let p = Number.isFinite(lat0) && Number.isFinite(lon0) ? { lat: lat0, lon: lon0 } : null;
    if (!p) {
      for (let i = 0; i < s.n; i++) if (valido(lat[i], lon[i])) { p = { lat: lat[i], lon: lon[i] }; break; }
      if (!p) return vazio("nenhuma posição GPS válida");
    }

    // passagens: menor distancia dentro de cada visita ao circulo
    const passagens = [];
    let dentro = false, longe = true, iMin = -1, dMin = Infinity;
    for (let i = 0; i < s.n; i++) {
      if (!valido(lat[i], lon[i])) continue;
      const d = hav(p.lat, p.lon, lat[i], lon[i]);
      if (d <= raio_m) {
        if (!dentro && longe) { dentro = true; longe = false; iMin = i; dMin = d; }
        else if (dentro && d < dMin) { iMin = i; dMin = d; }
      } else {
        if (dentro) { passagens.push(iMin); dentro = false; }
        if (d > 2 * raio_m) longe = true;
      }
    }
    if (dentro) passagens.push(iMin);

    const voltas = [];
    for (let k = 1; k < passagens.length; k++) {
      const i0 = passagens[k - 1], i1 = passagens[k];
      const dur = s.t[i1] - s.t[i0];
      if (dur < minVolta_s) continue;
      voltas.push({ n: voltas.length + 1, i0, i1, t0: s.t[i0], t1: s.t[i1], duracao_s: dur, dist_m: distancia(s, i0, i1) });
    }
    let melhor = null;
    for (const v of voltas) if (!melhor || v.duracao_s < melhor.duracao_s) melhor = v;
    const motivo = voltas.length ? "" : passagens.length < 2 ? "a moto não voltou ao ponto de largada" : "voltas mais curtas que o mínimo";
    return { ponto: p, raio_m, passagens, voltas, melhor: melhor ? melhor.n : null, motivo };
  }

  // distancia percorrida entre i0 e i1: usa s.dist (GPS filtrado ou integral da velocidade)
  function distancia(s, i0, i1) {
    if (s.dist && Number.isFinite(s.dist[i1]) && Number.isFinite(s.dist[i0])) return s.dist[i1] - s.dist[i0];
    return null;
  }

  function recortar(s, v) {
    const n = v.i1 - v.i0 + 1;
    const temHora = s.horaInicio !== null && s.horaInicio !== undefined;
    const base = temHora ? s.horaInicio : 0;
    const xs = Array.from({ length: n }, (_, k) => base + s.t[v.i0 + k] * 1000); // criar() usa o t real
    const colunas = {};
    const proprios = s.tCanal || {};
    for (const [id, ys] of Object.entries(s.canais)) if (!proprios[id]) colunas[id] = ys.slice(v.i0, v.i1 + 1);
    const nova = LAV.sessoes.criar({ nome: `${s.nome} · volta ${v.n}`, origem: s.origem, n, xs, colunas });
    if (!temHora) { nova.horaInicio = null; nova.tempoReal = s.tempoReal; }
    // canais em horario proprio (ESP32): recorta pelo TEMPO da volta, cada um no seu indice
    const tA = s.t[v.i0], tB = s.t[v.i1];
    for (const [id, tc] of Object.entries(proprios)) {
      const a = LAV.Plot.indice(tc, tA), b = LAV.Plot.indice(tc, tB + 1e-9);
      if (b - a < 1 || !s.canais[id]) continue;
      const t = Float64Array.from(tc.subarray(a, b), (x) => x - tA), ys = s.canais[id].slice(a, b);
      nova.canais[id] = ys; (nova.tCanal ||= {})[id] = t;
      nova.qualidade[id] = LAV.sessoes.qualidade(ys, t, id);
      nova.quebra[id] = s.quebra?.[id];
      if (s.barramento?.[id]) (nova.barramento ||= {})[id] = s.barramento[id];
    }
    nova.volta = { de: s.id, n: v.n };
    return nova;
  }

  return { dividir, recortar };
})();
