// =====================================================================================
// CSV: le os arquivos de ensaio (do botao "Download CSV" ou dos CSV antigos do Lucas)
// e devolve as colunas ja ligadas as variaveis do catalogo.
//
//   LAV.csv.ler(texto) -> { n, xs (ms desde 0h ou null), colunas: { acel_x: Float64Array, ... }, ignoradas }
// =====================================================================================
"use strict";

LAV.csv = (() => {
  // "Aceleracao X" -> "acel_x", usando os nomes possiveis de cada variavel no catalogo
  const porNome = {};
  for (const v of LAV.VARIAVEIS) for (const nome of v.csv) porNome[nome.trim().toLowerCase()] = v.id;

  // "19:25:34.673289" -> ms desde 0h
  function hora(txt) {
    const p = txt.split(":");
    if (p.length < 3) return NaN;
    return (+p[0] * 3600 + +p[1] * 60 + parseFloat(p[2])) * 1000;
  }

  function ler(texto) {
    const linhas = texto.split(/\r?\n/).filter((l) => l.trim() !== "");
    if (linhas.length < 2) throw new Error("arquivo vazio ou sem dados");
    const cab = linhas[0].split(",").map((c) => c.trim());
    const n = linhas.length - 1;
    const colunas = {};
    const mapa = []; // posicao da coluna -> id da variavel
    const ignoradas = [];
    let iHora = -1;
    cab.forEach((nome, k) => {
      const chave = nome.toLowerCase();
      if (chave === "horario") { iHora = k; return; }
      const id = porNome[chave];
      if (id && !colunas[id]) { colunas[id] = new Float64Array(n).fill(NaN); mapa[k] = id; }
      else ignoradas.push(nome);
    });
    if (!Object.keys(colunas).length) throw new Error("nenhuma coluna conhecida (esperado: Aceleracao X, Roll, ...)");

    let xs = iHora >= 0 ? new Float64Array(n) : null;
    for (let i = 0; i < n; i++) {
      const c = linhas[i + 1].split(",");
      for (let k = 0; k < c.length; k++) {
        const id = mapa[k];
        if (id) { const v = parseFloat(c[k]); colunas[id][i] = Number.isFinite(v) ? v : NaN; }
      }
      if (xs) xs[i] = hora(c[iHora] || "");
    }
    // ensaio que passa da meia-noite: continua contando o tempo
    if (xs) {
      let soma = 0;
      for (let i = 1; i < n; i++) { if (xs[i] + soma < xs[i - 1]) soma += 864e5; xs[i] += soma; }
      if (xs.some((v) => Number.isNaN(v))) xs = null;
    }
    // CSV antigos do Lucas: GPS e altitude gravados como int32 SEM sinal (ex.: 4033555155).
    // Converte (ver integrado/README_imu_gps.md) e registra que houve conversao.
    const conversoes = [];
    const comSinal = (v) => (v >= 2147483648 ? v - 4294967296 : v);
    for (const id of ["lat", "long"]) {
      const c = colunas[id];
      if (!c) continue;
      let conv = 0;
      for (let i = 0; i < n; i++) {
        let v = c[i];
        if (Math.abs(v) > 180) { // dddmm.mmmmm * 1e5
          const x = comSinal(v) / 1e5, graus = Math.trunc(x / 100);
          v = graus + (x - graus * 100) / 60; conv++;
        }
        c[i] = v === 0 || Math.abs(v) > 180 ? NaN : v; // 0 = sem fix
      }
      if (conv) conversoes.push(`${id}: int32 sem sinal (ddmm.mmmmm) → graus`);
    }
    if (colunas.altitude && colunas.altitude.some((v) => v > 2e7)) {
      const c = colunas.altitude;
      for (let i = 0; i < n; i++) if (c[i] > 2e7) c[i] = comSinal(Math.round(c[i] * 100)) / 100;
      conversoes.push("altitude: int32 sem sinal → m");
    }
    return { n, xs, colunas, ignoradas, conversoes };
  }

  // Media movel simples; janela 1 = sem filtro. Comeca parcial (como o app do Lucas).
  function mediaMovel(ys, janela) {
    if (janela <= 1) return ys;
    const out = new Float64Array(ys.length);
    let soma = 0, cont = 0;
    const fila = [];
    for (let i = 0; i < ys.length; i++) {
      const v = ys[i];
      fila.push(v);
      if (!Number.isNaN(v)) { soma += v; cont++; }
      if (fila.length > janela) { const s = fila.shift(); if (!Number.isNaN(s)) { soma -= s; cont--; } }
      out[i] = cont ? soma / cont : NaN;
    }
    return out;
  }

  function estatisticas(ys) {
    let max = -Infinity, min = Infinity, soma = 0, n = 0;
    for (const v of ys) { if (Number.isNaN(v)) continue; if (v > max) max = v; if (v < min) min = v; soma += v; n++; }
    return n ? { max, min, media: soma / n, n } : { max: null, min: null, media: null, n: 0 };
  }

  return { ler, mediaMovel, estatisticas };
})();
