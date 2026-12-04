// =====================================================================================
// LEGADO (achado 17 da revisao de nov/2026): NAO e usado pelo app (index.html usa js/plot.js).
// So a pagina de medicao teste_motor.html carrega este arquivo. Cores fixas (nao seguem o tema) e
// sem limpeza de observadores: nao reutilizar em telas novas.
//
// GRAFICO: motor de graficos em <canvas>, sem bibliotecas.
//
//   const g = new LAV.Grafico(canvas, { interativo: true });
//   g.definir({ xs, modoX: "tempo" | "amostra", series: [{ nome, cor, ys, visivel, casas, unidade }] });
//   g.desenhar();   // chamar a cada quadro; so redesenha se algo mudou
//
// - xs: lista de tempos (ms desde 0h) no modo "tempo"; ignorada no modo "amostra" (eixo = n da amostra)
// - modo xy (opcoes.xy): series[0].ys = eixo x, series[1].ys = eixo y (ex.: longitude x latitude)
// - com muitos pontos (CSV de 60 mil linhas), desenha so o minimo/maximo de cada coluna de pixels
// - interativo (mouse ou toque):
//     roda do mouse / pinca com dois dedos = zoom   arrastar = mover   duplo clique = voltar
//     cursor/dedo parado = ler os valores daquele instante
// - aoVivo: o grafico segue os dados novos; ao dar zoom ou arrastar ele PAUSA (para analisar)
//   e o duplo clique volta a seguir ao vivo
// - grupoCursor: graficos com o mesmo nome de grupo mostram o cursor no mesmo instante
// =====================================================================================
"use strict";

LAV.Grafico = class {
  constructor(canvas, opcoes = {}) {
    this.canvas = canvas;
    this.ctx = canvas.getContext("2d");
    this.xy = !!opcoes.xy;
    this.interativo = !!opcoes.interativo;
    this.aoVivo = !!opcoes.aoVivo;
    this.eixoX = opcoes.eixoX !== false; // mostrar numeros no eixo x
    this.quebraMs = opcoes.quebraMs ?? 1000; // no modo tempo, intervalo maior que isso quebra a linha
    this.grupoCursor = opcoes.grupoCursor || null;
    this.aoMudarVista = opcoes.aoMudarVista || null; // callback(pausado)
    this.xs = null;
    this.modoX = "amostra";
    this.series = [];
    this.vista = null; // [x0, x1] com zoom; null = tudo (ou "seguindo ao vivo")
    this.mouse = null; // posicao do cursor neste grafico (pixels css)
    this.sujo = true;
    if (this.interativo) this._ligarPonteiro();
    if (this.grupoCursor) LAV.Grafico._registrar(this);
    new ResizeObserver(() => (this.sujo = true)).observe(canvas);
  }

  // ---- cursor compartilhado entre graficos do mesmo grupo ----
  static _grupos = {};
  static _registrar(g) { (LAV.Grafico._grupos[g.grupoCursor] ||= new Set()).add(g); }
  _avisarCursor(xValor) {
    if (!this.grupoCursor) return;
    LAV.Grafico._grupos[this.grupoCursor].forEach((g) => {
      if (g !== this) { g.cursorExterno = xValor; g.sujo = true; }
    });
  }

  get pausado() { return this.vista !== null; }
  _definirVista(v) {
    const antes = this.pausado;
    this.vista = v;
    this.sujo = true;
    if (this.aoMudarVista && antes !== this.pausado) this.aoMudarVista(this.pausado);
  }

  // Imagem PNG do grafico (para relatorio)
  imagemPNG() { return this.canvas.toDataURL("image/png"); }

  // manterZoom: no ao vivo, chamar sempre com true (a pausa e o zoom do usuario sao preservados)
  definir({ xs = null, modoX = "amostra", series }, manterZoom = false) {
    this.xs = modoX === "tempo" ? xs : null;
    this.modoX = modoX;
    this.series = series;
    if (!manterZoom) this._definirVista(null);
    this.sujo = true;
  }

  resetarZoom() { this._definirVista(null); }

  // ---------------- helpers ----------------
  _n() { return this.series.reduce((m, s) => Math.max(m, s.ys.length), 0); }
  _x(i) { return this.xs ? this.xs[i] : i; }
  _dominio() {
    const n = this._n();
    if (n === 0) return [0, 1];
    const a = this._x(0), b = this._x(n - 1);
    return a === b ? [a - 1, b + 1] : [a, b];
  }
  // primeiro indice com x >= v (busca binaria; xs crescente)
  _indice(v) {
    const n = this._n();
    if (!this.xs) return Math.max(0, Math.min(n, Math.ceil(v)));
    let lo = 0, hi = n;
    while (lo < hi) { const m = (lo + hi) >> 1; if (this.xs[m] < v) lo = m + 1; else hi = m; }
    return lo;
  }
  static casasPara(faixa) { return Math.min(6, Math.max(0, Math.ceil(-Math.log10(faixa / 4)))); }
  static hora(ms, comDecimos) {
    const t = Math.max(0, ms);
    const h = Math.floor(t / 3.6e6), m = Math.floor((t % 3.6e6) / 6e4), s = (t % 6e4) / 1000;
    const p = (v) => String(Math.floor(v)).padStart(2, "0");
    return `${p(h)}:${p(m)}:${comDecimos ? s.toFixed(1).padStart(4, "0") : p(s)}`;
  }

  // ---------------- ponteiro (mouse e toque): zoom, arrasto, pinca, leitura ----------------
  _xDoPixel(px, vista) {
    const [v0, v1] = vista || this.vista || this._dominio();
    const { esq, larg } = this._area();
    return v0 + ((px - esq) / larg) * (v1 - v0);
  }

  // zoom por um fator em torno de um x (em unidades do eixo), limitado ao dominio
  _zoom(fator, centro, base) {
    const [d0, d1] = this._dominio();
    const [v0, v1] = base || this.vista || [d0, d1];
    let a = centro - (centro - v0) * fator, b = centro + (v1 - centro) * fator;
    const minimo = this.xs ? 200 : 5; // nao deixa aproximar mais que 0,2 s ou 5 amostras
    if (b - a < minimo) { const m = (a + b) / 2; a = m - minimo / 2; b = m + minimo / 2; }
    if (b - a >= d1 - d0) return this._definirVista(null);
    if (a < d0) { b += d0 - a; a = d0; }
    if (b > d1) { a -= b - d1; b = d1; }
    this._definirVista([a, b]);
  }

  _ligarPonteiro() {
    const c = this.canvas;
    c.style.touchAction = "none"; // o navegador nao rola a pagina ao tocar no grafico
    const toques = new Map(); // pointerId -> {x, y}
    let gesto = null;

    c.addEventListener("wheel", (e) => {
      if (this.xy || this._n() < 2) return;
      e.preventDefault();
      this._zoom(e.deltaY < 0 ? 0.8 : 1.25, this._xDoPixel(e.offsetX));
    }, { passive: false });

    c.addEventListener("pointerdown", (e) => {
      if (this.xy) return;
      try { c.setPointerCapture(e.pointerId); } catch { /* ponteiro ja solto: segue sem captura */ }
      toques.set(e.pointerId, { x: e.offsetX, y: e.offsetY });
      const base = this.vista || this._dominio();
      if (toques.size === 1) gesto = { tipo: "mover", px: e.offsetX, base: [...base] };
      if (toques.size === 2) {
        const [p, q] = [...toques.values()];
        gesto = { tipo: "pinca", dist: Math.abs(p.x - q.x) || 1, centro: this._xDoPixel((p.x + q.x) / 2), base: [...base] };
      }
    });

    c.addEventListener("pointermove", (e) => {
      this.mouse = { x: e.offsetX, y: e.offsetY };
      if (toques.has(e.pointerId)) toques.set(e.pointerId, { x: e.offsetX, y: e.offsetY });
      if (gesto?.tipo === "mover" && toques.size === 1 && Math.abs(e.offsetX - gesto.px) > 3) {
        const [d0, d1] = this._dominio();
        const [a0, b0] = gesto.base;
        const { larg } = this._area();
        let dx = ((gesto.px - e.offsetX) / larg) * (b0 - a0);
        dx = Math.max(d0 - a0, Math.min(d1 - b0, dx));
        this._definirVista([a0 + dx, b0 + dx]); // arrastar no ao vivo pausa
      } else if (gesto?.tipo === "pinca" && toques.size === 2) {
        const [p, q] = [...toques.values()];
        this._zoom(gesto.dist / (Math.abs(p.x - q.x) || 1), gesto.centro, gesto.base);
      }
      this.sujo = true;
    });

    let ultimoToque = 0;
    const soltar = (e) => {
      toques.delete(e.pointerId);
      if (toques.size === 0) gesto = null;
      // toque duplo (no toque o dblclick nem sempre chega)
      if (e.type === "pointerup" && e.pointerType === "touch") {
        if (e.timeStamp - ultimoToque < 300) this.resetarZoom();
        ultimoToque = e.timeStamp;
      }
      if (e.pointerType !== "mouse") { this.mouse = null; this._avisarCursor(null); }
      this.sujo = true;
    };
    c.addEventListener("pointerup", soltar);
    c.addEventListener("pointercancel", soltar);
    c.addEventListener("pointerleave", (e) => {
      if (e.pointerType === "mouse") { this.mouse = null; this._avisarCursor(null); this.sujo = true; }
    });
    c.addEventListener("dblclick", () => this.resetarZoom());
  }

  _area() {
    const r = this.canvas.getBoundingClientRect();
    const esq = this.xy ? 74 : 54, dir = 8, topo = 8, base = this.eixoX ? 22 : 8;
    return { esq, topo, larg: Math.max(10, r.width - esq - dir), alt: Math.max(10, r.height - topo - base), w: r.width, h: r.height };
  }

  // ---------------- desenho ----------------
  desenhar() {
    if (!this.sujo) return;
    this.sujo = false;
    const dpr = window.devicePixelRatio || 1;
    const A = this._area();
    const W = Math.round(A.w * dpr), H = Math.round(A.h * dpr);
    if (this.canvas.width !== W || this.canvas.height !== H) { this.canvas.width = W; this.canvas.height = H; }
    const ctx = this.ctx;
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, A.w, A.h);
    ctx.font = "11px system-ui, sans-serif";
    if (this._n() < 2) {
      ctx.fillStyle = "#757575";
      ctx.textAlign = "center";
      ctx.fillText("aguardando dados…", A.w / 2, A.h / 2);
      ctx.textAlign = "left";
      return;
    }
    this.xy ? this._desenharXY(ctx, A) : this._desenharLinhas(ctx, A);
  }

  _eixoY(ctx, A, min, max, casasMin = 0) {
    const casas = Math.max(casasMin, LAV.Grafico.casasPara(max - min));
    ctx.strokeStyle = "rgba(255,255,255,0.12)";
    ctx.fillStyle = "#bdbdbd";
    ctx.lineWidth = 1;
    for (let k = 0; k <= 4; k++) {
      const v = min + ((max - min) * k) / 4;
      const y = A.topo + A.alt - ((v - min) / (max - min)) * A.alt;
      ctx.beginPath(); ctx.moveTo(A.esq, y); ctx.lineTo(A.esq + A.larg, y); ctx.stroke();
      ctx.fillText(v.toFixed(casas), 2, y + 4);
    }
  }

  _desenharLinhas(ctx, A) {
    const [v0, v1] = this.vista || this._dominio();
    const n = this._n();
    const i0 = Math.max(0, this._indice(v0) - 1), i1 = Math.min(n - 1, this._indice(v1));
    const visiveis = this.series.filter((s) => s.visivel !== false);

    // faixa do eixo y so com o que esta na tela
    let min = Infinity, max = -Infinity;
    for (const s of visiveis) for (let i = i0; i <= i1; i++) {
      const v = s.ys[i];
      if (v === null || v === undefined || Number.isNaN(v)) continue;
      if (v < min) min = v; if (v > max) max = v;
    }
    if (!Number.isFinite(min)) { min = 0; max = 1; }
    if (min === max) { min -= 1; max += 1; }
    const folga = (max - min) * 0.08; min -= folga; max += folga;

    const px = (x) => A.esq + ((x - v0) / (v1 - v0)) * A.larg;
    const py = (v) => A.topo + A.alt - ((v - min) / (max - min)) * A.alt;
    this._eixoY(ctx, A, min, max);

    // eixo x
    if (this.eixoX) {
      ctx.fillStyle = "#bdbdbd";
      const span = v1 - v0;
      for (let k = 0; k <= 4; k++) {
        const v = v0 + (span * k) / 4;
        const t = this.modoX === "tempo" ? LAV.Grafico.hora(v, span < 20000) : String(Math.round(v));
        ctx.textAlign = k === 0 ? "left" : k === 4 ? "right" : "center";
        ctx.fillText(t, A.esq + (A.larg * k) / 4, A.h - 6);
      }
      ctx.textAlign = "left";
    }

    // linhas: com muitos pontos, so o min/max de cada coluna de pixels
    ctx.save();
    ctx.beginPath(); ctx.rect(A.esq, A.topo - 2, A.larg, A.alt + 4); ctx.clip();
    const denso = i1 - i0 > A.larg * 2;
    for (const s of visiveis) {
      ctx.strokeStyle = s.cor;
      ctx.globalAlpha = s.fraca ? 0.3 : 1;
      ctx.lineWidth = s.fraca ? 1 : 1.8;
      ctx.beginPath();
      let aberto = false, colAnt = null, cmin = 0, cmax = 0, xAnt = null;
      const fechaColuna = () => { if (colAnt !== null) { ctx.lineTo(colAnt, py(cmin)); ctx.lineTo(colAnt, py(cmax)); } };
      for (let i = i0; i <= i1; i++) {
        const v = s.ys[i];
        const x = this._x(i);
        const quebra = v === null || v === undefined || Number.isNaN(v) ||
          (this.xs && xAnt !== null && x - xAnt > this.quebraMs);
        xAnt = x;
        if (quebra) { if (denso) fechaColuna(); colAnt = null; aberto = false; if (v === null || Number.isNaN(v)) continue; }
        if (denso) {
          const col = Math.round(px(x));
          if (col !== colAnt) {
            fechaColuna();
            if (!aberto) { ctx.moveTo(col, py(v)); aberto = true; }
            colAnt = col; cmin = cmax = v;
          } else { if (v < cmin) cmin = v; if (v > cmax) cmax = v; }
        } else if (!aberto) { ctx.moveTo(px(x), py(v)); aberto = true; }
        else ctx.lineTo(px(x), py(v));
      }
      if (denso) fechaColuna();
      ctx.stroke();
    }
    ctx.restore();
    ctx.globalAlpha = 1;

    // aviso de pausa no ao vivo
    if (this.aoVivo && this.pausado) {
      const txt = "⏸ pausado — duplo clique volta ao vivo";
      const lw = ctx.measureText(txt).width + 14;
      ctx.fillStyle = "rgba(255,87,34,0.9)";
      ctx.fillRect(A.esq + A.larg - lw, A.topo, lw, 18);
      ctx.fillStyle = "#000";
      ctx.fillText(txt, A.esq + A.larg - lw + 7, A.topo + 13);
    }

    // leitura sob o cursor: o deste grafico ou, se nao houver, o de outro grafico do mesmo grupo
    let xv = null;
    if (this.interativo && this.mouse && this.mouse.x >= A.esq) {
      xv = v0 + ((this.mouse.x - A.esq) / A.larg) * (v1 - v0);
      this._avisarCursor(xv);
    } else if (this.cursorExterno !== null && this.cursorExterno !== undefined && this.modoX === "tempo") {
      xv = this.cursorExterno;
    }
    if (xv !== null && xv >= v0 && xv <= v1) {
      let i = Math.min(n - 1, this._indice(xv));
      if (i > 0 && Math.abs(this._x(i - 1) - xv) < Math.abs(this._x(i) - xv)) i--;
      const cx = px(this._x(i));
      ctx.strokeStyle = "rgba(255,255,255,0.5)";
      ctx.beginPath(); ctx.moveTo(cx, A.topo); ctx.lineTo(cx, A.topo + A.alt); ctx.stroke();
      const linhas = [this.modoX === "tempo" ? LAV.Grafico.hora(this._x(i), true) : `amostra ${i}`];
      const cores = ["#ffffff"];
      for (const s of visiveis) {
        if (s.fraca) continue;
        const v = s.ys[i];
        linhas.push(`${s.nome}: ${v === null || v === undefined || Number.isNaN(v) ? "—" : v.toFixed(s.casas ?? 2)} ${s.unidade || ""}`);
        cores.push(s.cor);
      }
      const larg = Math.max(...linhas.map((l) => ctx.measureText(l).width)) + 14;
      const bx = cx + larg + 12 > A.esq + A.larg ? cx - larg - 8 : cx + 8;
      ctx.fillStyle = "rgba(0,0,0,0.8)";
      ctx.fillRect(bx, A.topo + 4, larg, linhas.length * 15 + 8);
      linhas.forEach((l, k) => { ctx.fillStyle = cores[k]; ctx.fillText(l, bx + 7, A.topo + 18 + k * 15); });
    }
  }

  _desenharXY(ctx, A) {
    const xs = this.series[0].ys, ys = this.series[1].ys;
    const n = Math.min(xs.length, ys.length);
    let xmin = Infinity, xmax = -Infinity, ymin = Infinity, ymax = -Infinity;
    for (let i = 0; i < n; i++) {
      const x = xs[i], y = ys[i];
      if (x === null || y === null || Number.isNaN(x) || Number.isNaN(y)) continue;
      if (x < xmin) xmin = x; if (x > xmax) xmax = x; if (y < ymin) ymin = y; if (y > ymax) ymax = y;
    }
    if (!Number.isFinite(xmin)) return;
    if (xmin === xmax) { xmin -= 1e-5; xmax += 1e-5; }
    if (ymin === ymax) { ymin -= 1e-5; ymax += 1e-5; }
    const fy = (ymax - ymin) * 0.08; ymin -= fy; ymax += fy;
    this._eixoY(ctx, A, ymin, ymax, 4);
    if (this.eixoX) {
      ctx.fillStyle = "#bdbdbd";
      const casas = Math.max(4, LAV.Grafico.casasPara(xmax - xmin));
      ctx.fillText(xmin.toFixed(casas), A.esq, A.h - 6);
      ctx.textAlign = "right"; ctx.fillText(xmax.toFixed(casas), A.esq + A.larg, A.h - 6); ctx.textAlign = "left";
    }
    const passo = Math.max(1, Math.floor(n / 5000)); // ate ~5000 pontos na tela
    ctx.fillStyle = this.series[0].cor;
    for (let i = 0; i < n; i += passo) {
      const x = xs[i], y = ys[i];
      if (x === null || y === null || Number.isNaN(x) || Number.isNaN(y)) continue;
      ctx.fillRect(A.esq + ((x - xmin) / (xmax - xmin)) * A.larg - 1.5, A.topo + A.alt - ((y - ymin) / (ymax - ymin)) * A.alt - 1.5, 3, 3);
    }
  }
};
