// Regressao: aviso de nova versao (js/versao.js) com fetch e DOM falsos.
"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const { criarContexto, carregar } = require("./carregar");

function montar(versoes) {
  const ctx = criarContexto();
  let i = 0;
  const corpo = [];
  ctx.fetch = async () => ({ ok: true, json: async () => ({ versao: versoes[Math.min(i++, versoes.length - 1)] }) });
  ctx.document.body = { appendChild: (el) => corpo.push(el) };
  ctx.document.getElementById = (id) => corpo.find((e) => e.id === id) || null;
  ctx.document.querySelector = () => null;
  carregar(ctx, ["js/catalogo.js", "js/canais.js", "js/conexao.js", "js/dados.js", "js/csv.js", "js/sessoes.js"]);
  ctx.LAV.h = () => { const el = { id: "aviso-versao", remove() {}, querySelector: () => ({ set onclick(f) {}, set textContent(t) {} }) }; return el; };
  ctx.LAV.esc = (s) => String(s);
  ctx.location.pathname = "/fase_a/"; ctx.location.search = "?tela=analises&abertura=1"; ctx.location.hash = "#/analises";
  let foi = null;
  ctx.location.replace = (u) => { foi = u; };
  ctx.Date = Date;
  require("node:vm").runInContext(require("node:fs").readFileSync(require("node:path").join(__dirname, "..", "..", "js/versao.js"), "utf8"), ctx);
  return { ctx, V: ctx.LAV.versao, corpo, foi: () => foi };
}

test("mesma versao: sem aviso", async () => {
  const { V, corpo } = montar(["abc 1", "abc 1"]);
  await V.verificar(); await V.verificar();
  assert.equal(V.atual(), "abc 1"); assert.equal(corpo.length, 0);
});

test("versao publicada mudou: mostra aviso uma vez", async () => {
  const { V, corpo } = montar(["abc 1", "def 2", "def 2"]);
  await V.verificar(); await V.verificar(); await V.verificar();
  assert.equal(V.nova(), "def 2"); assert.equal(corpo.length, 1);
});

test("recarregar troca ?abertura e preserva tela e hash", () => {
  const { V, foi } = montar(["abc 1"]);
  V.recarregar();
  assert.match(foi(), /^\/fase_a\/\?tela=analises&abertura=\d+#\/analises$/);
  assert.doesNotMatch(foi(), /abertura=1#/);
});

test("nao recarrega sozinho se ha ensaio aberto na memoria", () => {
  const { ctx, V } = montar(["abc 1"]);
  assert.equal(V.podeAuto(), true);
  ctx.LAV.sessoes.lista.push({ id: "x" });
  assert.equal(V.podeAuto(), false);
});
