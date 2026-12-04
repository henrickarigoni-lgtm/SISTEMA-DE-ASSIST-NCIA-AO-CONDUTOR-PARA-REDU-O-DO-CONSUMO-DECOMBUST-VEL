// Grafico de linhas minimo em <canvas>, sem bibliotecas.
// Guarda os ultimos N pontos de cada serie e redesenha so quando ha dado novo.
"use strict";

class Grafico {
  constructor(canvas, series, opcoes = {}) {
    this.canvas = canvas;
    this.ctx = canvas.getContext("2d");
    this.series = series;                 // [{ cor, nome }]
    this.maxPontos = opcoes.maxPontos || 150;
    this.modoXY = opcoes.modoXY || false; // true: dispersao (ex.: longitude x latitude)
    this.dados = series.map(() => []);
    this.sujo = true;
  }

  adicionar(valores) {
    valores.forEach((v, i) => {
      if (v === null || v === undefined || Number.isNaN(v)) return;
      const lista = this.dados[i];
      lista.push(v);
      if (lista.length > this.maxPontos) lista.shift();
    });
    this.sujo = true;
  }

  // Ajusta a resolucao interna do canvas ao tamanho na tela (nitido em qualquer monitor)
  _redimensionar() {
    const r = this.canvas.getBoundingClientRect();
    const dpr = window.devicePixelRatio || 1;
    const w = Math.round(r.width * dpr), h = Math.round(r.height * dpr);
    if (this.canvas.width !== w || this.canvas.height !== h) {
      this.canvas.width = w;
      this.canvas.height = h;
    }
    return { w, h, dpr };
  }

  desenhar() {
    if (!this.sujo) return;
    this.sujo = false;
    const { w, h, dpr } = this._redimensionar();
    const ctx = this.ctx;
    const m = (this.modoXY ? 62 : 34) * dpr; // margem para os numeros do eixo (GPS tem mais casas)
    ctx.clearRect(0, 0, w, h);

    const todos = this.modoXY ? this.dados[1] : this.dados.flat();
    if (todos.length < 2) return;
    let min = Math.min(...todos), max = Math.max(...todos);
    if (min === max) { min -= 1; max += 1; }
    const folga = (max - min) * 0.1;
    min -= folga; max += folga;
    const y = (v) => h - 6 * dpr - ((v - min) / (max - min)) * (h - 12 * dpr);

    // Grade e escala
    ctx.strokeStyle = "rgba(255,255,255,0.12)";
    ctx.fillStyle = "#bdbdbd";
    ctx.font = `${10 * dpr}px system-ui, sans-serif`;
    ctx.lineWidth = 1;
    // casas decimais conforme a faixa: 0 para faixa >= 10, mais casas para faixas pequenas (ex.: GPS)
    const casas = Math.min(6, Math.max(0, Math.ceil(-Math.log10((max - min) / 4))));
    for (let i = 0; i <= 4; i++) {
      const v = min + ((max - min) * i) / 4;
      const yy = y(v);
      ctx.beginPath(); ctx.moveTo(m, yy); ctx.lineTo(w, yy); ctx.stroke();
      ctx.fillText(v.toFixed(casas), 2, yy + 3 * dpr);
    }

    if (this.modoXY) {
      // dados[0] = x (longitude), dados[1] = y (latitude)
      const xs = this.dados[0];
      let xmin = Math.min(...xs), xmax = Math.max(...xs);
      if (xmin === xmax) { xmin -= 1e-5; xmax += 1e-5; }
      const x = (v) => m + ((v - xmin) / (xmax - xmin)) * (w - m - 6 * dpr);
      ctx.fillStyle = this.series[0].cor;
      for (let i = 0; i < Math.min(xs.length, this.dados[1].length); i++) {
        ctx.beginPath();
        ctx.arc(x(xs[i]), y(this.dados[1][i]), 2.5 * dpr, 0, Math.PI * 2);
        ctx.fill();
      }
      return;
    }

    const passo = (w - m) / (this.maxPontos - 1);
    ctx.lineWidth = 2 * dpr;
    this.series.forEach((s, i) => {
      const lista = this.dados[i];
      if (lista.length < 2) return;
      const x0 = w - (lista.length - 1) * passo; // pontos novos entram pela direita
      ctx.strokeStyle = s.cor;
      ctx.beginPath();
      lista.forEach((v, j) => (j ? ctx.lineTo(x0 + j * passo, y(v)) : ctx.moveTo(x0, y(v))));
      ctx.stroke();
    });
  }
}
