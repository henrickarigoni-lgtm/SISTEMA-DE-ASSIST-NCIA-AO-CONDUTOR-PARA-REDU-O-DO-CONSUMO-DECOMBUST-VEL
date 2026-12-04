// Regressao: orientacao por audio (js/orientacao.js). Relogio, dados e "voz" falsos.
"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const { criarContexto, carregar, BASE } = require("./carregar");

function montar() {
  const ctx = carregar(criarContexto(), [...BASE, "js/orientacao.js"]);
  const O = ctx.LAV.orientacao;
  let t = 100;
  const dados = {};
  const falas = [], bipes = [];
  O.io.agora = () => t;
  O.io.valor = (id) => dados[id] ?? null;
  O.io.falar = (item) => { falas.push(item.texto); return "voz de teste"; };
  O.io.bipe = (p) => bipes.push(p);
  O.cfg.ativo = true;
  const set = (id, v, extra = {}) => (dados[id] = { v, idade_s: 0.2, simulado: false, ...extra });
  return { ctx, O, set, falas, bipes, passar: (s) => (t += s), dados };
}
const rec = (extra = {}) => ({ id: "x", texto: "Troque para a 4ª.", prioridade: 2, origem: "teste", confianca: 0.9, dados: [], ...extra });

test("fala, toca o bipe certo e registra", () => {
  const { O, falas, bipes } = montar();
  const r = O.recomendar(rec());
  assert.equal(r.status, "falada"); assert.deepEqual(falas, ["Troque para a 4ª."]); assert.deepEqual([...bipes], [2]);
});

test("audio desligado, confianca baixa e dado velho sao suprimidos com motivo", () => {
  const { O, set } = montar();
  O.cfg.ativo = false;
  assert.match(O.recomendar(rec()).motivo, /áudio desligado/);
  O.cfg.ativo = true;
  assert.match(O.recomendar(rec({ id: "b", confianca: 0.3 })).motivo, /confiança baixa/);
  set("rpm_motor", 8000, { idade_s: 5 });
  assert.match(O.recomendar(rec({ id: "c", dados: ["rpm_motor"] })).motivo, /dado velho/);
  assert.match(O.recomendar(rec({ id: "d", dados: ["marcha"] })).motivo, /sem dado de marcha/);
});

test("intervalo minimo e repeticao; alerta (prioridade 1) ignora o intervalo", () => {
  const { O, passar } = montar();
  O.recomendar(rec({ id: "a" }));
  passar(2);
  assert.match(O.recomendar(rec({ id: "b" })).motivo, /intervalo mínimo/);
  assert.equal(O.recomendar(rec({ id: "c", prioridade: 1, texto: "Freio quente." })).status, "falada");
  passar(10);
  assert.match(O.recomendar(rec({ id: "a" })).motivo, /repetida/);
});

test("em curva a mensagem e ADIADA e toca quando a moto endireita", () => {
  const { O, set, falas, passar } = montar();
  set("roll", 35);
  const r = O.recomendar(rec());
  assert.equal(r.status, "adiada"); assert.match(r.motivo, /em curva/); assert.equal(falas.length, 0);
  passar(1); O.tick(); assert.equal(falas.length, 0);
  set("roll", 3); passar(1); O.tick();
  assert.equal(r.status, "falada"); assert.equal(falas.length, 1);
});

test("adiada demais e descartada; frenagem forte tambem adia", () => {
  const { O, set, passar } = montar();
  set("acel_x", -6);
  const r = O.recomendar(rec());
  assert.match(r.motivo, /frenagem forte/);
  passar(O.cfg.adiarMax_s + 1); O.tick();
  assert.equal(r.status, "descartada");
});

test("mede se o piloto seguiu (marcha esperada no prazo) e se nao seguiu", () => {
  const { O, set, passar } = montar();
  set("marcha", 3);
  const r = O.recomendar(rec({ esperado: { canal: "marcha", valor: 4, prazo_s: 6 } }));
  passar(2.5); set("marcha", 4); O.tick();
  assert.deepEqual(JSON.parse(JSON.stringify(r.seguiu)), { ok: true, s: 2.5 });
  passar(20);
  set("marcha", 4);
  const r2 = O.recomendar(rec({ id: "y", texto: "Troque para a 5ª.", esperado: { canal: "marcha", valor: 5, prazo_s: 6 } }));
  passar(7); O.tick();
  assert.equal(r2.seguiu.ok, false);
});

test("regras de teste: rpm alto gera 'Troque para a 4ª' marcada como regra (nao MPC) e simulada", () => {
  const { O, set, falas } = montar();
  set("rpm_motor", 8200, { simulado: true }); set("marcha", 3, { simulado: true });
  O.tick();
  assert.deepEqual(falas, ["Troque para a 4ª."]);
  const r = O.registro[0];
  assert.match(r.origem, /regra de teste/); assert.equal(r.simulado, true);
  O.tick(); O.tick();
  assert.equal(O.registro.length, 1); // condicao continua: nao enche o registro
});

test("recomendacao do MPC pelo backend entra na mesma fila e respeita a confianca", () => {
  const { ctx, O, falas } = montar();
  ctx.LAV.conexao.__receberTeste({ tipo: "mpc_recomendacao", id: "acel", texto: "Alivie o acelerador.", prioridade: 2, confianca: 0.9 });
  assert.equal(O.registro[0].origem, "MPC"); assert.deepEqual(falas, ["Alivie o acelerador."]);
  ctx.LAV.conexao.__receberTeste({ tipo: "mpc_recomendacao", id: "x2", texto: "Teste.", prioridade: 1, confianca: 0.2 });
  assert.match(O.registro[0].motivo, /confiança baixa/);
});

test("CSV do registro tem cabecalho e uma linha por mensagem", () => {
  const { O } = montar();
  O.recomendar(rec());
  const linhas = O.csv().split("\n");
  assert.match(linhas[0], /^hora,texto,prioridade,origem,confianca,simulado,status/);
  assert.equal(linhas.length, 2);
});

test("indice de frases: sabe quais frases tem arquivo na voz escolhida e troca de voz", async () => {
  const { ctx } = montar();
  const O = ctx.LAV.orientacao;
  ctx.fetch = async () => ({ ok: true, json: async () => ({ frases: { sobe_4: "Troque para a quarta.", x: "X" },
    vozes: { espeak_masc: { rotulo: "eSpeak", frases: ["sobe_4"] }, minha_voz: { rotulo: "Minha voz", frases: ["x"] } } }) });
  await O.carregarIndice();
  O.trocarVoz("espeak_masc");
  assert.equal(O.temArquivo("sobe_4"), true);
  assert.equal(O.temArquivo("x"), false);       // nao existe na voz atual
  O.trocarVoz("minha_voz");
  assert.equal(O.temArquivo("x"), true);
  assert.equal(O.temArquivo("sobe_4"), false);  // cairia na voz do navegador
});

test("regras de teste mandam o id da frase (para tocar o arquivo certo)", () => {
  const { O, set } = montar();
  set("rpm_motor", 8200); set("marcha", 3);
  O.tick();
  assert.equal(O.registro[0].frase, "sobe_4");
});

test("voz escolhida ausente neste computador: usa a melhor disponivel (minha_voz > piper > espeak)", async () => {
  const { ctx } = montar();
  const O = ctx.LAV.orientacao;
  ctx.fetch = async () => ({ ok: true, json: async () => ({ frases: { a: "A" }, vozes: { espeak_fem: { rotulo: "f", frases: ["a"] }, piper_faber: { rotulo: "p", frases: ["a"] } } }) });
  await O.carregarIndice();
  O.trocarVoz("minha_voz");               // nao existe aqui
  assert.equal(O.vozEfetiva(), "piper_faber");
});
