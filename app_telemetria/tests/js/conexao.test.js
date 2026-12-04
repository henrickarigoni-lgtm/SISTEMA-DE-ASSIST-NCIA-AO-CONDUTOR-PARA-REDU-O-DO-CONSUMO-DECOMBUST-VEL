// Regressao: estados de conexao (js/conexao.js) com Socket.IO FALSO — sem rede, sem backend.
"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const { criarContexto, carregar } = require("./carregar");

function socketFalso() {
  const h = {};
  const s = { connected: false, enviados: [], on: (ev, f) => (h[ev] = f), emit: (ev, d) => s.enviados.push([ev, d]),
    disparar: (ev, ...a) => { if (ev === "connect") s.connected = true; if (ev === "disconnect") s.connected = false; h[ev]?.(...a); } };
  return s;
}
function montar() {
  let sock = null;
  const ctx = criarContexto({ io: () => (sock = socketFalso()) });
  carregar(ctx, ["js/catalogo.js", "js/canais.js", "js/conexao.js"]);
  const C = ctx.LAV.conexao;
  C.iniciar();
  return { ctx, C, sock: () => sock };
}

test("servidor/tunel fora do ar: mensagem clara e nova tentativa", () => {
  const { ctx, C } = montar();
  ctx.__scripts[0].onerror();                 // /socket.io/socket.io.js nao carregou
  assert.equal(C.estado.conectado, false);
  assert.match(C.estado.mensagem, /inacessível.*servidor ou túnel.*tentativa 1/);
  assert.equal(ctx.__timeouts.length, 1);     // agenda nova tentativa
  ctx.__timeouts.shift()();                   // 2a tentativa tambem falha: espera dobra
  ctx.__scripts[1].onerror();
  assert.match(C.estado.mensagem, /tentativa 2, nova em 6 s/);
});

test("online -> offline -> reconexao, com tempo fora", () => {
  const { ctx, C, sock } = montar();
  ctx.__scripts[0].onload();
  sock().disparar("connect");
  assert.equal(C.estado.mensagem, "Conectado ao backend");
  ctx.__avancar(1000);
  sock().disparar("disconnect", "transport close");
  assert.equal(C.estado.conectado, false);
  assert.match(C.estado.mensagem, /perdida \(transport close\)/);
  sock().disparar("connect_error");
  assert.match(C.estado.mensagem, /tentativa 1/);
  ctx.__avancar(7000);
  sock().disparar("connect");
  assert.equal(C.estado.conectado, true);
  assert.match(C.estado.mensagem, /Reconectado ao backend \(ficou 7 s fora\)/);
});

test("conectado sem dados: o resumo avisa ha quanto tempo nada chega", () => {
  const { ctx, C, sock } = montar();
  ctx.__scripts[0].onload();
  sock().disparar("connect");
  assert.match(C.resumo(), /aguardando dados/);
  sock().disparar("send", JSON.stringify({ roll: 1 }));
  assert.equal(C.resumo(), "Conectado ao backend");
  ctx.__avancar(10000);
  assert.match(C.resumo(), /sem dados há 10 s/);
});

test("JSON quebrado do backend nao derruba a tela e conta erro", () => {
  const { ctx, C, sock } = montar();
  const recebidos = [];
  C.aoReceber((d) => recebidos.push(d));
  ctx.__scripts[0].onload();
  sock().disparar("send", "{quebrado");
  sock().disparar("send", 42);
  sock().disparar("send", { roll: 2 });
  assert.equal(C.estado.erros, 2);
  assert.equal(recebidos.length, 1);
});

test("enviar so funciona conectado", () => {
  const { ctx, C, sock } = montar();
  ctx.__scripts[0].onload();
  assert.equal(C.enviar({ tipo: "x" }), false);
  sock().disparar("connect");
  assert.equal(C.enviar({ tipo: "x" }), true);
  assert.equal(sock().enviados.length, 1);
});
