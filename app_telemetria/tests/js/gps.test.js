// Regressao: GPS e qualidade dos CSV do Lucas (js/csv.js + js/sessoes.js).
"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const { criarContexto, carregar, BASE, RAIZ } = require("./carregar");

const L = carregar(criarContexto(), BASE).LAV;
const CSV = (f) => path.join(RAIZ, "..", "codigo_lucas", "lavisualizar", f);
function sessao(f) {
  const c = L.csv.ler(fs.readFileSync(CSV(f), "utf8"));
  return L.sessoes.criar({ nome: f, origem: "arquivo", n: c.n, xs: c.xs, colunas: c.colunas, conversoes: c.conversoes });
}
const temCsv = fs.existsSync(CSV("TESTEOITO_FUNFANDO.csv"));

test("salto: 40 km/h com GPS de 1 Hz gravado a 100 Hz -> 0 saltos (antigo: 767 saltos falsos, 654,9 m)", () => {
  // 60 s, linha a cada 10 ms, posicao nova a cada 1 s, 11,1 m/s para o norte
  const n = 6000, t = new Float64Array(n), lat = new Float64Array(n), lon = new Float64Array(n).fill(-48.88);
  const mPorGrau = 111195;
  for (let i = 0; i < n; i++) { t[i] = i / 100; lat[i] = -26.24 + (11.1 * Math.floor(t[i])) / mPorGrau; }
  const g = L.sessoes.analisarGps(lat, lon, t);
  assert.equal(g.saltos, 0);
  assert.equal(g.fixes, 60);
  assert.ok(Math.abs(g.comprimento - 11.1 * 59) < 1, g.comprimento);  // ~655 m
  assert.ok(g.pctRepetido > 98);
});

test("salto verdadeiro (posicao 2 km longe por 1 fix) e descartado", () => {
  const t = [0, 1, 2, 3], lat = [-26.24, -26.2399, -26.22, -26.2398], lon = [-48.88, -48.88, -48.88, -48.88];
  const g = L.sessoes.analisarGps(lat, lon, t);
  assert.equal(g.saltos, 1);
  assert.ok(g.comprimento < 30);
});

test("GPS dos CSV: conversao int32 sem sinal cai na UFSC Joinville", { skip: !temCsv && "CSV do Lucas ausente" }, () => {
  const s = sessao("TESTEOITO_FUNFANDO.csv");
  const i = s.canais.lat.findIndex((v) => !Number.isNaN(v));
  assert.ok(Math.abs(s.canais.lat[i] + 26.2353) < 0.01);
  assert.ok(Math.abs(s.canais.long[i] + 48.886) < 0.01);
});

test("achado 6: oito = 646,05 m (percurso entre posicoes novas); GPS ~1,9 Hz, ~98 % repetido", { skip: !temCsv && "CSV ausente" }, () => {
  const s = sessao("TESTEOITO_FUNFANDO.csv");
  assert.equal(s.gps.fixes, 347);
  assert.equal(s.gps.saltos, 0);
  assert.equal(+s.dist[s.n - 1].toFixed(2), 646.05);
  assert.ok(s.gps.taxaFixHz > 1.8 && s.gps.taxaFixHz < 2.0);
  assert.ok(s.gps.pctRepetido > 98 && s.gps.pctRepetido < 98.5);
});

test("dados15: GPS ~1,2 Hz, 98,8 % repetido, 340,26 m", { skip: !temCsv && "CSV ausente" }, () => {
  const s = sessao("dados15.csv");
  assert.equal(s.gps.fixes, 714);
  assert.equal(+s.dist[s.n - 1].toFixed(2), 340.26);
  assert.ok(Math.abs(s.gps.pctRepetido - 98.8) < 0.1);
});

test("veloc_hall fora da faixa: 10,2 % (dados15) e 2,2 % (oito); valores NAO sao apagados", { skip: !temCsv && "CSV ausente" }, () => {
  const a = sessao("dados15.csv"), b = sessao("TESTEOITO_FUNFANDO.csv");
  assert.equal(+a.qualidade.veloc_hall.pctFora.toFixed(1), 10.2);
  assert.equal(+b.qualidade.veloc_hall.pctFora.toFixed(1), 2.2);
  assert.ok(Math.max(...a.canais.veloc_hall.filter((v) => !Number.isNaN(v))) > 1000); // bruto preservado
});
