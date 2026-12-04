// Regressao: proveniencia e horario dos canais ao vivo (js/canais_vivo.js).
// Rodar: node --test tests/js
"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const { criarContexto, carregar, BASE } = require("./carregar");

function novo() {
  const ctx = carregar(criarContexto(), BASE);
  return { ctx, V: ctx.LAV.vivo, enviar: (m) => ctx.LAV.conexao.__receberTeste(m) };
}
// objetos vem de outro "realm" (vm): compara pelo conteudo
const igual = (a, b, m) => assert.deepEqual(JSON.parse(JSON.stringify(a)), b, m);
const msg = (bar, sim, tMs, amostras, extra = {}) => ({ fonte: "esp32", barramento: bar, simulado: sim, t_ms: tMs, amostras, ...extra });

test("achado 1: simulado -> real troca a proveniencia (antes ficava esp32/interno + simulado)", () => {
  const { ctx, V, enviar } = novo();
  enviar(msg("interno", true, 1000, { rpm_motor: [[1000, 1500]] }));
  let u = V.ultimo("rpm_motor");
  assert.equal(u.fonte, "esp32/interno"); assert.equal(u.simulado, true);
  ctx.__avancar(100);
  enviar(msg("obd", false, 50000, { rpm_motor: [[50000, 2200]] }));
  u = V.ultimo("rpm_motor");
  assert.equal(u.fonte, "esp32/obd"); assert.equal(u.simulado, false); assert.equal(u.v, 2200); assert.equal(u.nFontes, 2);
});

test("duas fontes para o mesmo canal: series separadas, real recente tem prioridade", () => {
  const { ctx, V, enviar } = novo();
  for (let k = 0; k < 5; k++) {
    enviar(msg("obd", false, 1000 + 100 * k, { rpm_motor: [[1000 + 100 * k, 2000 + k]] }));
    enviar(msg("interno", true, 9000 + 100 * k, { rpm_motor: [[9000 + 100 * k, 1000 + k]] }));
    ctx.__avancar(100);
  }
  const f = V.fontesDe("rpm_motor");
  igual(f.map((x) => [x.chave, x.n]).sort(), [["esp32/interno/sim", 5], ["esp32/obd", 5]]);
  const s = V.serie("rpm_motor", 60000);
  assert.equal(s.fonte, "esp32/obd");
  igual([...s.ys], [2000, 2001, 2002, 2003, 2004]); // nao mistura com a simulada
  // a real para de chegar: depois de VELHO_S a simulada (recente) passa a ser mostrada
  for (let k = 0; k < 30; k++) { ctx.__avancar(100); enviar(msg("interno", true, 9500 + 100 * k, { rpm_motor: [[9500 + 100 * k, 1100]] })); }
  assert.equal(V.ultimo("rpm_motor").simulado, true);
});

test("achado 2: usa o horario da ORIGEM, nao o de chegada; lote com amostras espacadas", () => {
  const { ctx, V, enviar } = novo();
  // 5 amostras medidas a cada 130 ms chegam juntas num unico lote
  enviar(msg("obd", false, 1520, { rpm_motor: [1000, 1130, 1260, 1390, 1520].map((t, k) => [t, 1500 + k]) }));
  const s = V.serie("rpm_motor", 60000);
  const dt = [...s.xs].slice(1).map((x, i) => +(x - s.xs[i]).toFixed(3));
  igual(dt, [0.13, 0.13, 0.13, 0.13]); // antes: todas no mesmo instante de chegada
});

test("lote atrasado fica no instante medido; fora de ordem e inserido no lugar", () => {
  const { ctx, V, enviar } = novo();
  enviar(msg("obd", false, 10000, { rpm_motor: [[10000, 1]] }));      // latencia minima define o offset
  ctx.__avancar(1000);
  enviar(msg("obd", false, 11000, { rpm_motor: [[11000, 2]] }));
  ctx.__avancar(1500);                                                   // este chega 0,5 s atrasado
  enviar(msg("obd", false, 12000, { rpm_motor: [[12000, 3]] }));
  enviar(msg("obd", false, 12000, { rpm_motor: [[11500, 2.5]] }));     // fora de ordem
  const s = V.serie("rpm_motor", 60000);
  igual([...s.ys], [1, 2, 2.5, 3]);
  const x = [...s.xs].map((v) => +(v - s.xs[0]).toFixed(3));
  igual(x, [0, 1, 1.5, 2]);                                   // horario de medicao, nao de chegada (2,5 s)
  assert.equal(V.fontesDe("rpm_motor")[0].atrasadas, 1);
});

test("reinicio do ESP32 (t_ms volta) refaz o offset sem quebrar a ordem", () => {
  const { ctx, V, enviar } = novo();
  enviar(msg("obd", false, 600000, { rpm_motor: [[600000, 1]] }));
  ctx.__avancar(2000);
  enviar(msg("obd", false, 50, { rpm_motor: [[50, 2]] }));
  const s = V.serie("rpm_motor", 60000);
  assert.ok(s.xs[1] > s.xs[0]);
  assert.ok(Math.abs(s.xs[1] - s.xs[0] - 2) < 0.01);
});

test("valores invalidos nao entram; formato antigo (so 'canais') ainda funciona", () => {
  const { V, enviar } = novo();
  enviar(msg("obd", false, 1000, { rpm_motor: [[1000, null], [1001, "abc"], [1002, 1500]] }));
  enviar({ fonte: "esp32", barramento: "analog", simulado: false, t_ms: 2000, canais: { map_kpa: 55 } });
  assert.equal(V.fontesDe("rpm_motor")[0].n, 1);
  assert.equal(V.ultimo("map_kpa").v, 55);
});

test("achado 4: canal sem dado ha mais de LIMITE_S some (dado velho nao aparece como atual)", () => {
  const { ctx, V, enviar } = novo();
  enviar(msg("obd", false, 1000, { rpm_motor: [[1000, 1500]] }));
  ctx.__avancar((V.LIMITE_S - 1) * 1000);
  assert.ok(V.ultimo("rpm_motor"));
  ctx.__avancar(2000);
  assert.equal(V.ultimo("rpm_motor"), null);
  assert.equal(V.serie("rpm_motor", 60000).ys.length, 0);
});
