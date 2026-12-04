// =====================================================================================
// DADOS: motor central dos dados ao vivo. Guarda o historico recente de TODAS as variaveis
// do catalogo em buffers circulares (memoria fixa, nao cresce), com o horario de chegada.
// Todas as telas leem daqui, em vez de cada uma guardar sua copia.
//
//   LAV.dados.janela(ids, ultimos)  -> { xs, series: { id: Float64Array } }  (ultimas N amostras)
//   LAV.dados.ultimo(id)            -> ultimo valor (ou null)
//   LAV.dados.versao                -> muda a cada amostra nova (para redesenhar so quando precisa)
//   LAV.dados.limpar()              -> zera o historico
// =====================================================================================
"use strict";

LAV.BufferCircular = class {
  constructor(capacidade) {
    this.cap = capacidade;
    this.v = new Float64Array(capacidade).fill(NaN);
    this.inicio = 0; // posicao do mais antigo
    this.n = 0;
  }
  push(x) {
    const pos = (this.inicio + this.n) % this.cap;
    this.v[pos] = x;
    if (this.n < this.cap) this.n++; else this.inicio = (this.inicio + 1) % this.cap;
  }
  // copia as ultimas `qtd` amostras em ordem (mais antiga -> mais nova)
  ultimas(qtd) {
    const k = Math.min(qtd, this.n);
    const out = new Float64Array(k);
    const ini = (this.inicio + this.n - k) % this.cap;
    const parte1 = Math.min(k, this.cap - ini);
    out.set(this.v.subarray(ini, ini + parte1), 0);
    if (parte1 < k) out.set(this.v.subarray(0, k - parte1), parte1);
    return out;
  }
  ultimo() { return this.n ? this.v[(this.inicio + this.n - 1) % this.cap] : NaN; }
  limpar() { this.inicio = 0; this.n = 0; }
};

LAV.dados = (() => {
  const CAPACIDADE = 3000; // ~5 min a 10 Hz
  const tempo = new LAV.BufferCircular(CAPACIDADE); // ms desde 0h (horario local de chegada)
  // Um buffer por canal que existia quando o app abriu. Canal criado depois (LAV.registrarCanal:
  // sinal novo da ponte, coluna de um log) NAO passa por aqui: antes o laco percorria
  // LAV.VARIAVEIS, encontrava o canal novo sem buffer, estourava e a versao parava de andar
  // (a Analise ao vivo congelava e "Capturar ao vivo" quebrava).
  const buf = Object.fromEntries(LAV.VARIAVEIS.map((v) => [v.id, new LAV.BufferCircular(CAPACIDADE)]));
  const ids = Object.keys(buf);
  const api = { versao: 0, capacidade: CAPACIDADE };

  function agoraMs() {
    const d = new Date();
    return ((d.getHours() * 60 + d.getMinutes()) * 60 + d.getSeconds()) * 1000 + d.getMilliseconds();
  }

  LAV.conexao.aoReceber((dado) => {
    tempo.push(agoraMs());
    for (const id of ids) {
      const n = LAV.numero(dado[id]);
      buf[id].push(n === null ? NaN : n);
    }
    api.versao++;
  });

  api.tamanho = () => tempo.n;
  api.ultimo = (id) => { const v = buf[id] ? buf[id].ultimo() : NaN; return Number.isNaN(v) ? null : v; };
  api.janela = (lista, ultimos = CAPACIDADE) => {
    const xs = tempo.ultimas(ultimos);
    return { xs, series: Object.fromEntries(lista.map((id) => [id, buf[id] ? buf[id].ultimas(ultimos) : new Float64Array(xs.length).fill(NaN)])) };
  };
  api.limpar = () => { tempo.limpar(); Object.values(buf).forEach((b) => b.limpar()); api.versao++; };
  return api;
})();
