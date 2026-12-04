// Diagnostico (nao e teste): mede GPS e veloc_hall dos CSV do Lucas com o codigo do app.
// node tests/js/medir_gps.js
"use strict";
const fs = require("node:fs");
const path = require("node:path");
const { criarContexto, carregar, BASE, RAIZ } = require("./carregar");
const ctx = carregar(criarContexto(), BASE);
const L = ctx.LAV;
for (const f of ["dados15.csv", "TESTEOITO_FUNFANDO.csv"]) {
  const txt = fs.readFileSync(path.join(RAIZ, "..", "codigo_lucas", "lavisualizar", f), "utf8");
  const c = L.csv.ler(txt);
  const s = L.sessoes.criar({ nome: f, origem: "arquivo", n: c.n, xs: c.xs, colunas: c.colunas, conversoes: c.conversoes });
  const la = s.canais.lat, lo = s.canais.long, t = s.t;
  let validos = 0, fixes = 0, antLa = NaN, antLo = NaN, todos = 0, fixDist = 0, fixAnt = null;
  for (let i = 0; i < la.length; i++) {
    if (Number.isNaN(la[i]) || Number.isNaN(lo[i])) continue;
    validos++;
    if (la[i] !== antLa || lo[i] !== antLo) {
      fixes++;
      if (fixAnt) fixDist += L.sessoes.haversine(fixAnt[0], fixAnt[1], la[i], lo[i]);
      fixAnt = [la[i], lo[i]];
    }
    antLa = la[i]; antLo = lo[i];
  }
  const g = L.gps ? L.gps.analisar(la, lo, t) : null;
  const q = s.qualidade;
  console.log(JSON.stringify({
    arquivo: f, linhas: c.n, duracao_s: +s.duracao.toFixed(1), gps_validos: validos,
    fixes_novos: fixes, taxa_fix_hz: +(fixes / s.duracao).toFixed(2), pct_repetido: +(100 * (1 - fixes / validos)).toFixed(1),
    dist_sessao_m: s.dist ? +s.dist[s.n - 1].toFixed(2) : null, dist_fonte: s.distFonte,
    soma_entre_fixes_sem_filtro_m: +fixDist.toFixed(2), gps_novo: g,
    veloc_hall_pct_fora: +q.veloc_hall.pctFora.toFixed(1), veloc_hall_max: Math.max(...s.canais.veloc_hall.filter((v) => !Number.isNaN(v))),
    rot_pct_fora: +q.rot.pctFora.toFixed(1),
  }));
}
