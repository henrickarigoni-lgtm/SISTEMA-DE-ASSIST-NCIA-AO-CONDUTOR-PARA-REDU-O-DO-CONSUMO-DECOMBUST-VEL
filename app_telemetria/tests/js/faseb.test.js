// Fase B (motor): replay, simulador de falhas, voltas e modelo do dashboard.
// Rodar: node --test tests/js
"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const { criarContexto, carregar, BASE } = require("./carregar");

const FASEB = ["js/falhas.js", "js/replay.js", "js/voltas.js", "js/dashboard.js"];
function novo() {
  const ctx = carregar(criarContexto(), [...BASE, ...FASEB]);
  const recebidas = [];
  ctx.LAV.conexao.aoReceber((m) => recebidas.push(m));
  return { ctx, L: ctx.LAV, recebidas };
}
const js = (o) => JSON.parse(JSON.stringify(o));

// pista circular de ~100 m de raio, uma volta a cada `periodo` s, 10 Hz (dado SINTETICO de teste)
function pista(L, { voltas = 3, periodo = 30, hz = 10 } = {}) {
  const n = voltas * periodo * hz + 1;
  const xs = [], lat = new Float64Array(n), lon = new Float64Array(n), veloc = new Float64Array(n);
  const R = 100 / 111320;
  for (let i = 0; i < n; i++) {
    const a = (2 * Math.PI * i) / (periodo * hz);
    xs.push(36000000 + (i * 1000) / hz);
    lat[i] = -26.2365 + R * Math.sin(a);
    lon[i] = -48.8848 + (R * (1 - Math.cos(a))) / Math.cos((26.2365 * Math.PI) / 180);
    veloc[i] = i % 7 === 3 ? NaN : 75;
  }
  return L.sessoes.criar({ nome: "pista teste", origem: "csv", n, xs, colunas: { lat, long: lon, veloc } });
}

test("replay: entrega no ritmo do relogio, marca simulado, pausa e para", () => {
  const { ctx, L, recebidas } = novo();
  const s = pista(L);
  L.replay.iniciar(s);
  assert.equal(L.conexao.DEMO, true);
  assert.match(L.conexao.resumo(), /Replay: pista teste \(simulado\)/);
  ctx.__avancar(1000); L.replay.tick();
  assert.equal(recebidas.length, 11); // t = 0 .. 1,0 s a 10 Hz
  assert.equal(recebidas[0].replay, true); assert.equal(recebidas[0].simulado, true);
  assert.equal(recebidas[0].Horario, "10:00:00");
  assert.equal("veloc" in recebidas[3], false, "NaN nao vira valor");
  L.replay.velocidade(4);
  ctx.__avancar(500); L.replay.tick();
  assert.equal(recebidas.length, 31); // +2 s virtuais
  L.replay.pausar(); ctx.__avancar(5000); L.replay.tick();
  assert.equal(recebidas.length, 31, "pausado nao entrega");
  L.replay.parar();
  assert.equal(L.conexao.DEMO, false);
  assert.equal(L.conexao.injetar({ veloc: 1 }), false, "sem replay nao injeta");
});

test("replay: buscar pula sem entregar e o fim pausa (laco recomeca)", () => {
  const { ctx, L, recebidas } = novo();
  const s = pista(L, { voltas: 1 });
  L.replay.iniciar(s);
  L.replay.buscar(29);
  ctx.__avancar(2000); L.replay.tick();
  assert.equal(recebidas[0].t_replay >= 29, true);
  assert.equal(js(L.replay.estado()).fim, true);
  L.replay.laco(true); L.replay.continuar();
  ctx.__avancar(100); L.replay.tick();
  assert.equal(js(L.replay.estado()).fim, false);
});

test("falhas: cada tipo estraga so o que deve e marca falha_simulada", () => {
  const { L } = novo();
  const F = L.falhas;
  const m = { veloc: 50, lat: -26.2, long: -48.8, rpm_motor: 3000, termopar1: 80, t_replay: 12 };
  F.definir([{ tipo: "perda_gps", inicio_s: 10, duracao_s: 5 }]);
  let q = js(F.aplicar(m, 12))[0];
  assert.equal("lat" in q || "long" in q || "veloc" in q, false);
  assert.equal(q.rpm_motor, 3000); assert.deepEqual(q.falha_simulada, ["perda_gps"]);
  assert.equal(js(F.aplicar(m, 16))[0].lat, -26.2, "fora da janela nao mexe");
  assert.equal("falha_simulada" in m, false, "nao altera o quadro original");

  F.definir([{ tipo: "lacuna_can", inicio_s: 0, duracao_s: 99 }]);
  q = js(F.aplicar(m, 1))[0];
  assert.equal("rpm_motor" in q, false); assert.equal(q.veloc, 50);
  assert.equal(F.aplicar({ barramento: "obd", amostras: {} }, 1).length, 0);

  F.definir([{ tipo: "fora_faixa", inicio_s: 0, duracao_s: 99, canais: ["veloc"] }]);
  q = js(F.aplicar(m, 1))[0];
  assert.equal(L.naFaixa("veloc", q.veloc), false);

  F.definir([{ tipo: "perda_sensor", inicio_s: 0, duracao_s: Infinity, canais: ["termopar1"] }]);
  assert.equal("termopar1" in js(F.aplicar(m, 500))[0], false);

  F.definir([{ tipo: "desconexao", inicio_s: 0, duracao_s: 5 }]);
  assert.equal(F.aplicar(m, 1).length, 0);

  F.definir([{ tipo: "atraso", inicio_s: 0, duracao_s: 5, atraso_ms: 1500 }]);
  assert.equal(F.aplicar(m, 1).length, 0);
  assert.equal(F.liberar(2).length, 0);
  assert.equal(F.liberar(2.5).length, 1);

  assert.throws(() => F.definir([{ tipo: "xyz", inicio_s: 0, duracao_s: 1 }]));
  assert.throws(() => F.definir([{ tipo: "perda_sensor", inicio_s: 0, duracao_s: 1 }]));
  for (const id of Object.keys(F.CENARIOS)) F.cenario(id); // todos os cenarios prontos validam
});

test("falhas + replay: tunel apaga o GPS so na janela", () => {
  const { ctx, L, recebidas } = novo();
  L.falhas.cenario("tunel");
  L.replay.iniciar(pista(L));
  ctx.__avancar(30000); L.replay.tick();
  const dentro = recebidas.filter((m) => m.t_replay >= 10 && m.t_replay < 25);
  const fora = recebidas.filter((m) => m.t_replay < 10);
  assert.equal(dentro.every((m) => !("lat" in m) && m.simulado), true);
  assert.equal(fora.every((m) => "lat" in m), true);
});

test("voltas: 3 voltas de 30 s na pista circular", () => {
  const { L } = novo();
  const s = pista(L, { voltas: 3, periodo: 30 });
  const r = js(L.voltas.dividir(s));
  assert.equal(r.voltas.length, 3);
  for (const v of r.voltas) assert.ok(Math.abs(v.duracao_s - 30) < 0.2, `duracao ${v.duracao_s}`);
  assert.ok(r.melhor >= 1);
  const v1 = L.voltas.recortar(s, r.voltas[0]);
  assert.equal(v1.t[0], 0); assert.ok(Math.abs(v1.duracao - 30) < 0.2);
  assert.equal(js(L.voltas.dividir({ n: 3, t: [0, 1, 2], canais: {} })).motivo, "sessão sem latitude/longitude");
});

test("dashboard: prontos validos, sobreposicao barrada, salvar/copiar/importar", () => {
  const { L } = novo();
  const D = L.dashboard;
  for (const p of D.PRONTOS) assert.deepEqual(js(D.validar(p)), { ok: true, erros: [] }, p.id);
  const base = { id: "t1", nome: "Teste", colunas: 12, linhas: 6, widgets: [] };
  let l = D.adicionar(base, { tipo: "mapa" });
  l = D.adicionar(l, { tipo: "indicador", canais: ["veloc"] });
  assert.equal(l.widgets[1].x, 4, "vai para o primeiro lugar livre");
  assert.throws(() => D.mover(l, "w2", 0, 0), /sobrep/);
  assert.throws(() => D.adicionar(l, { tipo: "grafico", canais: [] }), /canais/);
  assert.throws(() => D.adicionar(l, { tipo: "indicador", canais: ["nao_existe"] }), /desconhecido/);
  D.salvar(l);
  assert.equal(D.obter("t1").widgets.length, 2);
  D.definirAtivo("t1"); assert.equal(D.ativo().id, "t1");
  assert.throws(() => D.salvar({ ...D.PRONTOS[0] }), /pronto/);
  const c = D.copiar("pista");
  assert.notEqual(c.id, "pista");
  const imp = D.importar(D.exportar("t1"));
  assert.notEqual(imp.id, "t1");
  D.remover("t1"); assert.equal(D.obter("t1"), null);
});
