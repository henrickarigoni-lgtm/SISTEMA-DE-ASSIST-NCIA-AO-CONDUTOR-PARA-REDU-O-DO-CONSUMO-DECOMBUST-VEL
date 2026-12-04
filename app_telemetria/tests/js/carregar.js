// Carrega os scripts do app (feitos para o navegador) num contexto isolado do Node, com
// relogio, timers, localStorage e document falsos. Nada de rede.
"use strict";
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const RAIZ = path.join(__dirname, "..", "..");

function criarContexto({ demo = false, io = null } = {}) {
  const intervalos = [];
  const armazem = new Map();
  let agora = 1000;
  const scripts = [];
  const ctx = {
    console,
    Float64Array, Map, Set, Math, JSON, Date, Number, Object, Array, String, Promise, Error, TypeError,
    performance: { now: () => agora },
    setInterval: (f, ms) => { intervalos.push({ f, ms }); return intervalos.length; },
    clearInterval: () => {},
    setTimeout: (f) => { ctx.__timeouts.push(f); return 1; },
    __timeouts: [],
    localStorage: { getItem: (k) => (armazem.has(k) ? armazem.get(k) : null), setItem: (k, v) => armazem.set(k, String(v)), removeItem: (k) => armazem.delete(k) },
    location: { protocol: "http:", origin: "http://127.0.0.1:9", search: demo ? "?demo=1" : "", hash: "" },
    URLSearchParams,
    document: {
      head: { appendChild: (el) => { scripts.push(el); } },
      createElement: () => ({ remove() {}, set src(v) { this._src = v; }, get src() { return this._src; } }),
    },
    io,
  };
  ctx.window = ctx;
  vm.createContext(ctx);
  ctx.__avancar = (ms) => { agora += ms; };
  ctx.__intervalos = intervalos;
  ctx.__scripts = scripts;
  return ctx;
}

function carregar(ctx, arquivos) {
  for (const a of arquivos) vm.runInContext(fs.readFileSync(path.join(RAIZ, a), "utf8"), ctx, { filename: a });
  return ctx;
}

const BASE = ["js/catalogo.js", "js/canais.js", "js/can_catalogo_dids.js", "js/can_catalogo.js", "js/dados_falsos.js",
  "js/conexao.js", "js/dados.js", "js/csv.js", "js/sessoes.js", "js/plot.js", "js/canais_vivo.js"];

module.exports = { criarContexto, carregar, BASE, RAIZ };
