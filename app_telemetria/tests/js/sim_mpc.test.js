// Regressao: tradutor MPC -> frase (js/orientacao.js) e simulador de MPC (js/sim_mpc.js).
"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const { criarContexto, carregar, BASE } = require("./carregar");

function montar() {
  const ctx = carregar(criarContexto(), [...BASE, "js/orientacao.js", "js/tracados_referencia.js", "js/sim_mpc.js"]);
  return { ctx, O: ctx.LAV.orientacao, S: ctx.LAV.simMPC, LAMPERT: ctx.LAV.TRACADOS_REF[0] };
}
const igual = (a, b) => assert.deepEqual(JSON.parse(JSON.stringify(a)), b);

test("numeros por extenso e em pedacos (0..299)", () => {
  const { O } = montar();
  const casos = { 0: "zero", 7: "sete", 15: "quinze", 20: "vinte", 65: "sessenta e cinco", 100: "cem", 120: "cento e vinte", 145: "cento e quarenta e cinco", 200: "duzentos", 250: "duzentos e cinquenta" };
  for (const [n, t] of Object.entries(casos)) assert.equal(O.numeroTexto(+n), t, n);
  igual(O.numeroPecas(65), ["n60", "e", "n5"]);
  igual(O.numeroPecas(145), ["cento", "e", "n40", "e", "n5"]);
  igual(O.numeroPecas(100), ["n100"]);
  assert.equal(O.numeroPecas(300), null);
  // todo pedaco gerado existe no vocabulario de audio (audio/frases/frases.json)
  const voc = require("../../audio/frases/frases.json").pecas;
  for (let n = 0; n <= 299; n++) for (const p of O.numeroPecas(n)) assert.ok(voc[p], `${n}: pedaco ${p} sem audio`);
});

test("tradutor: arredonda para o piloto agir e monta texto + pedacos", () => {
  const { O } = montar();
  igual(O.compor({ acao: "velocidade_alvo", valor: 62.4 }), { id: "vel_60", texto: "Velocidade sessenta.", pecas: ["velocidade", "n60"] });
  igual(O.compor({ acao: "acelerar_ate", valor: 47.6 }), { id: "acel_50", texto: "Acelere até cinquenta.", pecas: ["acelere_ate", "n50"] });
  igual(O.compor({ acao: "frear_em", distancia_m: 83 }), { id: "frear_80", texto: "Freie em oitenta metros.", pecas: ["freie_em", "n80", "metros"] });
  igual(O.compor({ acao: "frear_em", distancia_m: 9 }), { id: "freie_agora", texto: "Freie agora.", pecas: ["freie_agora"] });
  assert.equal(O.compor({ texto: "Texto livre" }).pecas, null); // sem audio pronto: voz do navegador
});

test("perfil do Lampert: 30 pontos, freio antes das curvas e limites respeitados", () => {
  const { S, LAMPERT } = montar();
  const P = S.calcularPerfil(LAMPERT);
  assert.equal(P.pontos.length, 30);
  assert.ok(Math.abs(P.L - 1674) < 60, P.L);                      // mesmo comprimento do tracado
  const vMax = S.p.vMax_kmh / 3.6;
  for (let i = 0; i < P.v.length; i++) assert.ok(P.v[i] <= Math.min(P.vCurva[i], vMax) + 1e-9);
  for (let i = 1; i < P.v.length; i++) {                          // nunca freia/acelera acima dos limites
    const dv2 = P.v[i] ** 2 - P.v[i - 1] ** 2;
    assert.ok(dv2 <= 2 * S.p.aAcel * P.ds + 1e-6 && -dv2 <= 2 * S.p.aFreio * P.ds + 1e-6, `i=${i}`);
  }
  assert.ok(P.zonas.length >= 3, "a rotatoria e as esquinas exigem frenagem");
  const freios = P.pontos.filter((q) => q.msg.acao === "frear_em");
  assert.ok(freios.length >= 3);
  for (const q of freios) assert.ok(q.msg.distancia_m >= 0 && q.msg.distancia_m <= S.p.avisoFreio_m);
});

test("volta simulada emite os 30 pontos pela fila de seguranca (sem audio real)", () => {
  const { ctx, O, S, LAMPERT } = montar();
  O.cfg.ativo = true;
  const falas = [];
  O.io.falar = (item) => { falas.push(item.texto); return "teste"; };
  O.io.bipe = () => {};
  let t = 0; O.io.agora = () => t;
  S.calcularPerfil(LAMPERT);
  S.iniciar(LAMPERT); S.parar();                                 // so prepara o estado
  for (let k = 0; k < 6000 && !S.estado().fim; k++) { t += 0.1; S.__passo(0.1); }
  const P = S.perfil();
  assert.ok(S.estado().fim, "volta terminou");
  assert.equal(P.pontos.filter((q) => q.item).length, 30);
  assert.ok(falas.length >= 5 && falas.length <= 30, falas.length); // parte e suprimida pelo intervalo
  assert.ok(P.pontos.some((q) => q.status === "suprimida" && /intervalo/.test(q.motivo)));
  assert.ok(O.registro.every((r) => r.simulado && r.origem === "simulador de MPC"));
});

test("aviso de freio de OUTRA curva nao e suprimido como repetido", () => {
  const { O } = montar();
  O.cfg.ativo = true; O.io.falar = () => "teste"; O.io.bipe = () => {};
  let t = 0; O.io.agora = () => t;
  assert.equal(O.recomendarMPC({ acao: "frear_em", distancia_m: 80, zona: 1, prioridade: 1, confianca: 0.9 }).status, "falada");
  t += 12;
  assert.equal(O.recomendarMPC({ acao: "frear_em", distancia_m: 80, zona: 2, prioridade: 1, confianca: 0.9 }).status, "falada");
  t += 12;
  assert.match(O.recomendarMPC({ acao: "frear_em", distancia_m: 80, zona: 2, prioridade: 1, confianca: 0.9 }).motivo, /repetida/); // mesma curva: repete nao
});
