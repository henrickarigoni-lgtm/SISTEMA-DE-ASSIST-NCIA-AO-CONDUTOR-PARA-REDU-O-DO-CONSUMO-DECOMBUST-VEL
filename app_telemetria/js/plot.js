// =====================================================================================
// PLOT: grafico de ANALISE e do AO VIVO (canvas, sem bibliotecas).
//
// LEITURA BRUTA. O grafico desenha os registros como foram gravados:
//   - cada amostra e ligada a seguinte NA ORDEM do arquivo; nada e mediado, filtrado ou agrupado;
//   - a linha QUEBRA onde nao ha dado: valor ausente (NaN) ou lacuna no tempo maior que
//     serie.quebra (o grafico nao risca uma reta inventada por cima de um buraco da aquisicao);
//   - com zoom, cada amostra ganha um ponto; uma amostra isolada entre lacunas aparece como ponto;
//   - dispersao desenha TODOS os pontos do trecho visivel (sem pular amostras);
//   - acima de LIMITE_BRUTO amostras visiveis por serie, cada coluna de pixel recebe o traco
//     exato que as amostras daquela coluna ocupam (primeira, minima, maxima, ultima). Os valores
//     continuam os do arquivo; o selo do painel avisa e o zoom volta ao desenho amostra a amostra.
//
// UM EIXO Y POR PAINEL. Unidades diferentes vao em paineis empilhados com o mesmo eixo X
// (quem monta e a tela); dois eixos Y no mesmo quadro inventam correlacao pela escala.
//
//   const p = new LAV.Plot(canvas, { grupo, eixoX, aoCursor, aoMudar });
//   p.definir({ series: [{ nome, cor, xs, ys, unidade, casas, quebra, fraca }], eixoX: { tipo, unidade }, dispersao });
//   cor = posicao na paleta (LAV.tema.serie). xs crescente (tempo/distancia); ys com NaN = sem dado.
//
// Mouse/toque:  roda = zoom em X      Ctrl+roda (ou roda sobre os numeros do eixo Y) = zoom em Y
//               arrastar = mover      Shift+arrastar = aproximar o trecho      pinca = zoom
//               clique/toque = marca A, depois B (mede o intervalo)          duplo clique = volta tudo
// Paineis do mesmo grupo dividem o zoom em X, o cursor e as marcas A/B.
// =====================================================================================
"use strict";

LAV.Plot = class {
  static grupos = {};
  static LIMITE_BRUTO = 40000;

  constructor(canvas, op = {}) {
    this.canvas = canvas; this.ctx = canvas.getContext("2d");
    this.grupo = op.grupo || null;
    this.aoCursor = op.aoCursor || null;
    this.aoMudar = op.aoMudar || null;       // zoom, dados ou marcas mudaram
    this.aoVistaUsuario = op.aoVistaUsuario || null; // o USUARIO mexeu no zoom em X (null = voltou a ver tudo)
    this.eixoXVisivel = op.eixoX !== false;
    this.series = []; this.eixoX = { tipo: "tempo" }; this.dispersao = false;
    this.vista = null; this.vistaY = null;   // null = tudo / automatico
    this.mouse = null; this.cursor = null; this.selecao = null;
    this.marcas = [];                        // medicao: [xA] ou [xA, xB]
    this.marcadores = null;                  // dispersao: indice destacado por serie (vem do cursor)
    this.info = { amostras: 0, modo: "" };   // o que o ultimo desenho mostrou
    this.versao = 0;
    this.sujo = this.baseSuja = true;
    if (this.grupo) (LAV.Plot.grupos[this.grupo] ||= new Set()).add(this);
    this._ligar();
    this._ro = new ResizeObserver(() => (this.sujo = this.baseSuja = true));
    this._ro.observe(canvas);
  }
  destruir() {
    if (this.grupo) LAV.Plot.grupos[this.grupo]?.delete(this);
    this._ro?.disconnect();
    this._desligar?.();
  }
  _irmaos(f) { if (this.grupo) LAV.Plot.grupos[this.grupo].forEach((p) => p !== this && f(p)); }
  _mudou() { this.versao++; this.aoMudar?.(this); }

  definir({ series, eixoX = { tipo: "tempo" }, dispersao = false }, manterZoom = true) {
    const mudouTipo = eixoX.tipo !== this.eixoX.tipo || dispersao !== this.dispersao;
    this.series = series; this.eixoX = eixoX; this.dispersao = dispersao;
    this._dom = null;
    if (!manterZoom || mudouTipo) { this.vista = null; this.vistaY = null; this.marcas = []; }
    else if (this.vista) { // zoom guardado que nao encosta mais nos dados (trocou de ensaio): volta a mostrar tudo
      const [d0, d1] = this._dominioX();
      if (this.vista[1] <= d0 || this.vista[0] >= d1) { this.vista = null; this.vistaY = null; }
    }
    this.sujo = this.baseSuja = true; this._mudou();
  }
  definirVista(v, propagar = true) {
    this.vista = v; this._anim = null; this.sujo = this.baseSuja = true; this._mudou();
    if (propagar) this.aoVistaUsuario?.(v);
    if (propagar && !this.dispersao) this._irmaos((p) => { if (!p.dispersao) p.definirVista(v, false); });
  }
  // ao vivo: a janela anda sozinha com o relogio (nao conta como acao do usuario)
  seguir(v) { this._anim = null; this.vista = v; this.sujo = this.baseSuja = true; }
  definirVistaY(v) { this.vistaY = v; this.sujo = this.baseSuja = true; }
  definirCursor(x, propagar = true) {
    this.cursor = x; this.sujo = true;
    if (propagar) { this._irmaos((p) => p.definirCursor(x, false)); this.aoCursor?.(x); }
  }
  definirMarcas(m, propagar = true) {
    this.marcas = m.slice(0, 2); this.sujo = true; this._mudou();
    if (propagar) this._irmaos((p) => p.definirMarcas(m, false));
  }
  // trecho que as estatisticas e a tabela devem usar: entre as marcas A e B, ou o que esta na tela
  intervalo() {
    if (this.marcas.length === 2) return [Math.min(...this.marcas), Math.max(...this.marcas)];
    return this.vista || this._dominioX();
  }
  voltarTudo() { this.definirMarcas([]); this.vistaY = null; this._irmaos((p) => { p.vistaY = null; }); this._irPara(null); }
  imagemPNG() { return this.canvas.toDataURL("image/png"); }

  // ---------- dominio e busca ----------
  _dominioX() {
    if (this._dom) return this._dom;
    let a = Infinity, b = -Infinity;
    for (const s of this.series) {
      if (s.visivel === false || !s.xs || !s.xs.length) continue;
      if (this.dispersao) { for (let i = 0; i < s.xs.length; i++) { const v = s.xs[i]; if (v === v) { if (v < a) a = v; if (v > b) b = v; } } }
      else { a = Math.min(a, LAV.Plot._primeiro(s.xs)); b = Math.max(b, LAV.Plot._ultimo(s.xs)); }
    }
    this._dom = !Number.isFinite(a) ? [0, 1] : a === b ? [a - 1, b + 1] : [a, b];
    return this._dom;
  }
  static _primeiro(xs) { for (let i = 0; i < xs.length; i++) if (!Number.isNaN(xs[i])) return xs[i]; return Infinity; }
  static _ultimo(xs) { for (let i = xs.length - 1; i >= 0; i--) if (!Number.isNaN(xs[i])) return xs[i]; return -Infinity; }
  static indice(xs, v) { // primeiro i com xs[i] >= v (xs crescente)
    let lo = 0, hi = xs.length;
    while (lo < hi) { const m = (lo + hi) >> 1; if (xs[m] < v) lo = m + 1; else hi = m; }
    return lo;
  }
  static maisProximo(xs, v) {
    if (!xs || !xs.length) return -1;
    let i = LAV.Plot.indice(xs, v);
    if (i >= xs.length) i = xs.length - 1;
    if (i > 0 && Math.abs(xs[i - 1] - v) < Math.abs(xs[i] - v)) i--;
    return i;
  }

  // ---------- escalas: divisoes "redondas" (1, 2, 5 x 10^n) ----------
  static passo(faixa, alvo) {
    const bruto = Math.abs(faixa) / Math.max(1, alvo);
    if (!(bruto > 0) || !Number.isFinite(bruto)) return 1;
    const p = 10 ** Math.floor(Math.log10(bruto)), f = bruto / p;
    return (f <= 1 ? 1 : f <= 2 ? 2 : f <= 5 ? 5 : 10) * p;
  }
  static PASSOS_TEMPO = [1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200];
  static divisoes(min, max, alvo = 5, tempo = false) {
    if (!(max > min)) return { passo: 1, valores: [min] };
    let p = LAV.Plot.passo(max - min, alvo);
    if (tempo && max - min >= 60) p = LAV.Plot.PASSOS_TEMPO.find((x) => x >= (max - min) / alvo) || p;
    const valores = [];
    for (let k = Math.ceil(min / p - 1e-9); k * p <= max + p * 1e-9; k++) valores.push(+(k * p).toPrecision(12));
    return { passo: p, valores };
  }
  static casas(faixa) { return Math.min(6, Math.max(0, Math.ceil(-Math.log10(Math.abs(faixa) / 4 || 1)))); }
  static casasDoPasso(p) { return Math.min(8, Math.max(0, -Math.floor(Math.log10(p) + 1e-9))); }
  static num(v, casas) { return (v < 0 ? "−" : "") + Math.abs(v).toFixed(casas).replace(".", ","); }
  // lacuna padrao de uma serie no tempo: 10 x o intervalo tipico (mediana) entre amostras
  static quebraDe(xs) {
    const n = xs ? xs.length : 0;
    if (n < 3) return Infinity;
    const passo = Math.max(1, Math.floor((n - 1) / 2000)), ds = [];
    for (let i = passo; i < n; i += passo) { const d = (xs[i] - xs[i - passo]) / passo; if (d > 0) ds.push(d); }
    if (!ds.length) return Infinity;
    ds.sort((a, b) => a - b);
    return 10 * ds[ds.length >> 1];
  }

  _fmtX(v, passo, comUnidade = true) {
    const t = this.eixoX.tipo, cd = LAV.Plot.casasDoPasso(passo);
    if (t === "tempo") {
      if (Math.abs(v) >= 60 || passo >= 60) {
        const neg = v < 0; v = Math.abs(v);
        const m = Math.floor(v / 60), s = v - m * 60, c = Math.min(3, cd);
        return `${neg ? "−" : ""}${m}:${s.toFixed(c).padStart(c ? c + 3 : 2, "0").replace(".", ",")}`;
      }
      if (passo < 0.001 * 0.999) return `${LAV.Plot.num(v * 1000, Math.max(0, cd - 3))}${comUnidade ? " ms" : ""}`;
      return `${LAV.Plot.num(v, cd)}${comUnidade ? " s" : ""}`;
    }
    if (t === "distancia") return passo >= 1000 ? `${LAV.Plot.num(v / 1000, 1)} km` : `${LAV.Plot.num(v, Math.min(2, cd))}${comUnidade ? " m" : ""}`;
    return `${LAV.Plot.num(v, cd)}${comUnidade && this.eixoX.unidade ? " " + this.eixoX.unidade : ""}`;
  }
  _fmtDelta(d) {
    if (this.eixoX.tipo === "tempo") {
      const ad = Math.abs(d), hz = ad > 0 ? 1 / ad : null;
      const txt = ad < 0.001 ? `${LAV.Plot.num(ad * 1e6, 0)} µs` : ad < 1 ? `${LAV.Plot.num(ad * 1000, ad < 0.01 ? 3 : 2)} ms` : `${LAV.Plot.num(ad, 3)} s`;
      return `Δt = ${txt}${hz ? ` · ${LAV.Plot.num(hz, hz < 10 ? 3 : hz < 1000 ? 2 : 0)} Hz` : ""}`;
    }
    if (this.eixoX.tipo === "distancia") return `Δd = ${LAV.Plot.num(Math.abs(d), 1)} m`;
    return `Δx = ${LAV.Plot.num(Math.abs(d), LAV.Plot.casas(Math.abs(d) || 1) + 1)}`;
  }

  // ---------- geometria ----------
  _visiveis() { return this.series.filter((s) => s.visivel !== false && s.xs && s.ys); }
  _area() {
    const r = this.canvas.getBoundingClientRect();
    const esq = 58, dir = 14, topo = 26, base = this.eixoXVisivel ? 26 : 10;
    return { esq, dir, topo, base, larg: Math.max(10, r.width - esq - dir), alt: Math.max(10, r.height - topo - base), w: r.width, h: r.height };
  }
  _xDoPixel(px) {
    const [v0, v1] = this.vista || this._dominioX();
    const A = this._area();
    return v0 + ((px - A.esq) / A.larg) * (v1 - v0);
  }
  _faixaIndices(s, v0, v1) {
    if (this.dispersao) return [0, Math.min(s.xs.length, s.ys.length) - 1];
    return [Math.max(0, LAV.Plot.indice(s.xs, v0) - 1), Math.min(Math.min(s.xs.length, s.ys.length) - 1, LAV.Plot.indice(s.xs, v1))];
  }
  // amostra mais proxima do pixel (para as marcas A/B encostarem num registro real)
  _encostar(px) {
    const x = this._xDoPixel(px);
    if (this.dispersao) return x;
    const [v0, v1] = this.vista || this._dominioX(), A = this._area();
    let melhor = x, dmin = 12; // ate 12 px
    for (const s of this._visiveis()) {
      if (s.fraca) continue;
      const i = LAV.Plot.maisProximo(s.xs, x);
      if (i < 0 || Number.isNaN(s.ys[i])) continue;
      const d = Math.abs(((s.xs[i] - x) / (v1 - v0)) * A.larg);
      if (d < dmin) { dmin = d; melhor = s.xs[i]; }
    }
    return melhor;
  }

  // ---------- zoom ----------
  _zoom(fator, centro, base, animar = false) {
    const [d0, d1] = this._dominioX();
    const [v0, v1] = base || this._anim?.para || this.vista || [d0, d1];
    let a = centro - (centro - v0) * fator, b = centro + (v1 - centro) * fator;
    const minimo = (d1 - d0) * 1e-7;
    if (b - a < minimo) return;
    if (b - a >= d1 - d0) return animar ? this._irPara(null) : this.definirVista(null);
    if (a < d0) { b += d0 - a; a = d0; }
    if (b > d1) { a -= b - d1; b = d1; }
    animar ? this._irPara([a, b]) : this.definirVista([a, b]);
  }
  // transicao curta do zoom (so o enquadramento se move; os dados sao os mesmos)
  _irPara(alvo) {
    const reduzido = typeof matchMedia === "function" && matchMedia("(prefers-reduced-motion: reduce)").matches;
    if (reduzido || this.dispersao) return this.definirVista(alvo);
    this.aoVistaUsuario?.(alvo);
    const de = this.vista || this._dominioX(), para = alvo || this._dominioX();
    this._anim = { de: [...de], para: [...para], fim: alvo, t0: performance.now(), dur: 140 };
    this.sujo = true;
  }
  _zoomY(fator, centroY) {
    const c = this._cache; if (!c) return;
    const [y0, y1] = [c.ymin, c.ymax];
    const a = centroY - (centroY - y0) * fator, b = centroY + (y1 - centroY) * fator;
    if (!(b - a > 0)) return;
    this.definirVistaY([a, b]);
  }

  _ligar() {
    const c = this.canvas;
    c.style.touchAction = "none";
    const toques = new Map();
    let gesto = null, ultimoToque = 0;
    const roda = (e) => {
      e.preventDefault();
      const A = this._area(), f = e.deltaY < 0 ? 0.8 : 1.25;
      if ((e.ctrlKey || e.offsetX < A.esq) && this._cache) {
        const k = this._cache; this._zoomY(f, k.ymax - ((e.offsetY - A.topo) / A.alt) * (k.ymax - k.ymin));
      } else this._zoom(f, this._xDoPixel(e.offsetX), null, true);
    };
    const baixou = (e) => {
      try { c.setPointerCapture(e.pointerId); } catch { /* sem captura */ }
      toques.set(e.pointerId, { x: e.offsetX });
      this._anim = null;
      const base = [...(this.vista || this._dominioX())];
      if (toques.size === 1) gesto = e.shiftKey ? { tipo: "selecao", x0: this._xDoPixel(e.offsetX), px: e.offsetX } : { tipo: "mover", px: e.offsetX, base, moveu: false };
      if (toques.size === 2) { const [p, q] = [...toques.values()]; gesto = { tipo: "pinca", dist: Math.abs(p.x - q.x) || 1, centro: this._xDoPixel((p.x + q.x) / 2), base, moveu: true }; }
    };
    const moveu = (e) => {
      this.mouse = { x: e.offsetX, y: e.offsetY, toque: e.pointerType !== "mouse" };
      if (toques.has(e.pointerId)) toques.set(e.pointerId, { x: e.offsetX });
      if (gesto?.tipo === "mover" && toques.size === 1 && Math.abs(e.offsetX - gesto.px) > 3) {
        gesto.moveu = true;
        const [d0, d1] = this._dominioX(), [a0, b0] = gesto.base;
        const A = this._area();
        let dx = ((gesto.px - e.offsetX) / A.larg) * (b0 - a0);
        dx = Math.max(d0 - a0, Math.min(d1 - b0, dx));
        if (b0 - a0 < d1 - d0) this.definirVista([a0 + dx, b0 + dx]);
      } else if (gesto?.tipo === "pinca" && toques.size === 2) {
        const [p, q] = [...toques.values()];
        this._zoom(gesto.dist / (Math.abs(p.x - q.x) || 1), gesto.centro, gesto.base);
      } else if (gesto?.tipo === "selecao") {
        this.selecao = [gesto.x0, this._xDoPixel(e.offsetX)];
      }
      if (!this.dispersao) this.definirCursor(this._xDoPixel(e.offsetX));
      this.sujo = true;
    };
    const soltou = (e) => {
      toques.delete(e.pointerId);
      const toque = e.type === "pointerup" && e.pointerType === "touch";
      const duplo = toque && e.timeStamp - ultimoToque < 300;
      if (toque) ultimoToque = e.timeStamp;
      if (gesto?.tipo === "selecao" && this.selecao) {
        const [a, b] = [...this.selecao].sort((x, y) => x - y);
        this.selecao = null;
        if (b > a) this.definirVista([a, b]);
      } else if (duplo) this.voltarTudo();
      else if (e.type === "pointerup" && gesto?.tipo === "mover" && !gesto.moveu && !this.dispersao && this._visiveis().length) {
        const x = this._encostar(e.offsetX); // clique sem arrastar: marca A, depois B; o terceiro recomeca
        this.definirMarcas(this.marcas.length >= 2 ? [x] : [...this.marcas, x]);
      }
      if (toques.size === 0) gesto = null;
      this.sujo = true;
    };
    const saiu = () => { if (this.mouse && !this.mouse.toque) this.mouse = null; this.sujo = true; };
    const duplo = () => this.voltarTudo();
    c.addEventListener("wheel", roda, { passive: false });
    c.addEventListener("pointerdown", baixou);
    c.addEventListener("pointermove", moveu);
    c.addEventListener("pointerup", soltou);
    c.addEventListener("pointercancel", soltou);
    c.addEventListener("pointerleave", saiu);
    c.addEventListener("dblclick", duplo);
    this._desligar = () => {
      c.removeEventListener("wheel", roda); c.removeEventListener("pointerdown", baixou); c.removeEventListener("pointermove", moveu);
      c.removeEventListener("pointerup", soltou); c.removeEventListener("pointercancel", soltou); c.removeEventListener("pointerleave", saiu);
      c.removeEventListener("dblclick", duplo);
    };
  }

  // ---------- desenho ----------
  // Duas camadas: a BASE (eixos + series, cara) fica num canvas guardado e so e refeita quando
  // dados/zoom/tamanho mudam; cursor, marcas e leitura sao desenhados por cima a cada movimento.
  desenhar() {
    if (this._anim) { // zoom em transicao
      const a = this._anim, k = Math.min(1, (performance.now() - a.t0) / a.dur), e = 1 - (1 - k) ** 3;
      const v = [a.de[0] + (a.para[0] - a.de[0]) * e, a.de[1] + (a.para[1] - a.de[1]) * e];
      const fim = k >= 1;
      this.vista = fim ? a.fim : v;
      if (!this.dispersao) this._irmaos((p) => { if (!p.dispersao) { p.vista = this.vista; p.sujo = p.baseSuja = true; if (fim) p._mudou(); } });
      if (fim) { this._anim = null; this._mudou(); }
      this.sujo = this.baseSuja = true;
    }
    if (!this.sujo) return;
    this.sujo = !!this._anim;
    const dpr = window.devicePixelRatio || 1;
    const r = this.canvas.getBoundingClientRect();
    const W = Math.round(r.width * dpr), H = Math.round(r.height * dpr);
    if (!W || !H) return;
    if (this.canvas.width !== W || this.canvas.height !== H) { this.canvas.width = W; this.canvas.height = H; this.baseSuja = true; }
    if (this.baseSuja || !this._base) {
      this._base ||= document.createElement("canvas");
      this._base.width = W; this._base.height = H;
      const bctx = this._base.getContext("2d");
      bctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      this._cache = this._desenharBase(bctx);
      this.baseSuja = false;
    }
    const ctx = this.ctx;
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.clearRect(0, 0, W, H);
    ctx.drawImage(this._base, 0, 0);
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    if (this._cache) this._desenharPorCima(ctx, this._cache);
  }

  _desenharBase(ctx) {
    const T = LAV.tema, vis = this._visiveis(), A = this._area();
    const fonte = "11px system-ui, -apple-system, 'Segoe UI', sans-serif";
    ctx.clearRect(0, 0, A.w, A.h);
    ctx.font = fonte; ctx.textBaseline = "alphabetic";
    this.info = { amostras: 0, modo: "" };
    if (!vis.length) {
      ctx.fillStyle = T.c("vazio"); ctx.textAlign = "center";
      ctx.fillText(this.textoVazio || "escolha canais na lista ao lado", A.w / 2, A.h / 2); ctx.textAlign = "left";
      return null;
    }
    const tempo = this.eixoX.tipo === "tempo" && !this.dispersao;
    const [v0, v1] = this.vista || this._dominioX();
    const px = (x) => A.esq + ((x - v0) / (v1 - v0)) * A.larg;

    // eixo Y: faixa do que esta visivel (ou a escolhida com Ctrl+roda)
    let ymin = Infinity, ymax = -Infinity;
    for (const s of vis) {
      const [i0, i1] = this._faixaIndices(s, v0, v1);
      for (let i = i0; i <= i1; i++) {
        const y = s.ys[i];
        if (y !== y || (this.dispersao && !(s.xs[i] >= v0 && s.xs[i] <= v1))) continue;
        if (y < ymin) ymin = y; if (y > ymax) ymax = y;
      }
    }
    if (!Number.isFinite(ymin)) { ymin = 0; ymax = 1; }
    if (ymin === ymax) { const d = Math.abs(ymin) > 1 ? Math.abs(ymin) * 0.05 : 1; ymin -= d; ymax += d; }
    if (this.vistaY) [ymin, ymax] = this.vistaY;
    else { const f = (ymax - ymin) * 0.07; ymin -= f; ymax += f; }
    const py = (v) => A.topo + A.alt - ((v - ymin) / (ymax - ymin)) * A.alt;

    // grade (fios solidos, discretos) e numeros
    const dy = LAV.Plot.divisoes(ymin, ymax, Math.max(2, Math.min(8, Math.round(A.alt / 44))));
    const dx = LAV.Plot.divisoes(v0, v1, Math.max(2, Math.min(10, Math.round(A.larg / 110))), this.eixoX.tipo === "tempo");
    const fio = (x0, y0, x1, y1) => { ctx.beginPath(); ctx.moveTo(x0, y0); ctx.lineTo(x1, y1); ctx.stroke(); };
    ctx.lineWidth = 1; ctx.strokeStyle = T.c("grade");
    for (const v of dy.valores) { const y = Math.round(py(v)) + 0.5; fio(A.esq, y, A.esq + A.larg, y); }
    for (const v of dx.valores) { const x = Math.round(px(v)) + 0.5; fio(x, A.topo, x, A.topo + A.alt); }
    ctx.strokeStyle = T.c("eixo");
    fio(A.esq + 0.5, A.topo, A.esq + 0.5, A.topo + A.alt + 0.5); fio(A.esq, A.topo + A.alt + 0.5, A.esq + A.larg, A.topo + A.alt + 0.5);
    const norm = vis.some((s) => s.normalizado);
    const cy = LAV.Plot.casasDoPasso(dy.passo);
    ctx.fillStyle = T.c("mudo"); ctx.textAlign = "right";
    for (const v of dy.valores) ctx.fillText(LAV.Plot.num(v, cy), A.esq - 7, py(v) + 4);
    const unidades = [...new Set(vis.map((s) => s.unidade || ""))];
    ctx.fillText(norm ? "0–1" : unidades.length === 1 ? unidades[0] : "", A.esq - 7, 15);
    if (this.eixoXVisivel) {
      ctx.textAlign = "center";
      dx.valores.forEach((v, k) => {
        const x = px(v), ult = k === dx.valores.length - 1;
        const txt = this._fmtX(v, dx.passo, ult);
        const w = ctx.measureText(txt).width;
        ctx.fillText(txt, Math.max(A.esq + w / 2 - 12, Math.min(A.esq + A.larg - w / 2 + 10, x)), A.topo + A.alt + 17);
      });
    }
    ctx.textAlign = "left";

    // series
    ctx.save();
    ctx.beginPath(); ctx.rect(A.esq, A.topo - 3, A.larg, A.alt + 6); ctx.clip();
    ctx.lineJoin = ctx.lineCap = "round";
    let amostras = 0, denso = false;
    for (const s of vis) {
      const cor = T.serie(s.cor);
      ctx.strokeStyle = ctx.fillStyle = cor;
      ctx.globalAlpha = s.fraca ? 0.38 : 1;
      ctx.lineWidth = s.fraca ? 1 : 2;
      const r = this.dispersao ? this._pontos(ctx, s, px, py, v0, v1) : this._linha(ctx, s, px, py, v0, v1, A, tempo);
      if (!s.fraca) { amostras += r.n; denso ||= r.denso; }
    }
    ctx.globalAlpha = 1;
    ctx.restore();
    this.info = { amostras, modo: this.dispersao ? "pontos" : denso ? "coluna" : "bruto" };

    // legenda no topo: traco na cor da serie + nome em tinta de texto (com 1 serie, o nome e o titulo)
    let lx = A.esq + 4;
    const nomes = vis.filter((s) => !s.fraca);
    for (let k = 0; k < nomes.length; k++) {
      const s = nomes[k], w = ctx.measureText(s.nome).width;
      if (lx + w + 24 > A.esq + A.larg - (k < nomes.length - 1 ? 34 : 0) && k > 0) {
        ctx.fillStyle = T.c("mudo"); ctx.fillText(`+${nomes.length - k}`, lx, 15); break;
      }
      ctx.strokeStyle = T.serie(s.cor); ctx.lineWidth = 2.5; ctx.lineCap = "round";
      fio(lx, 11, lx + 14, 11);
      ctx.fillStyle = nomes.length === 1 ? T.c("forte") : T.c("legenda");
      ctx.fillText(s.nome, lx + 20, 15);
      lx += w + 36;
    }
    // selo: quantas amostras estao na tela e como foram desenhadas
    const n = amostras.toLocaleString("pt-BR");
    const selo = this.dispersao ? `${n} pontos` : denso ? `${n} amostras · traço exato por coluna de pixel` : `${n} amostras · bruto`;
    ctx.font = "10px system-ui, -apple-system, 'Segoe UI', sans-serif";
    ctx.fillStyle = T.c("mudo"); ctx.textAlign = "right";
    ctx.fillText(selo, A.esq + A.larg - 6, A.topo + A.alt - 7);
    ctx.textAlign = "left"; ctx.font = fonte;
    return { A, v0, v1, px, py, ymin, ymax, tempo, dx, dy, vis };
  }

  // Linha: liga as amostras na ordem; quebra em NaN e em lacuna de tempo.
  _linha(ctx, s, px, py, v0, v1, A, tempo) {
    const [i0, i1] = this._faixaIndices(s, v0, v1);
    const n = Math.max(0, i1 - i0 + 1);
    const quebra = tempo && s.quebra > 0 ? s.quebra : Infinity;
    const xs = s.xs, ys = s.ys;
    const soltos = []; // amostras sem vizinha ligada: viram ponto
    let desenhadas = 0;
    ctx.beginPath();
    if (n <= LAV.Plot.LIMITE_BRUTO) {
      let aberto = 0, xa = 0, Xa = 0, Ya = 0;
      for (let i = i0; i <= i1; i++) {
        const x = xs[i], y = ys[i];
        if (y !== y || x !== x) { if (aberto === 1) soltos.push(Xa, Ya); aberto = 0; continue; }
        if (aberto && x - xa > quebra) { if (aberto === 1) soltos.push(Xa, Ya); aberto = 0; }
        const X = px(x), Y = py(y);
        if (aberto) ctx.lineTo(X, Y); else ctx.moveTo(X, Y);
        aberto++; xa = x; Xa = X; Ya = Y; desenhadas++;
      }
      if (aberto === 1) soltos.push(Xa, Ya);
      ctx.stroke();
      // com espaco entre as amostras, cada registro ganha o seu ponto
      const esp = desenhadas > 1 ? A.larg / desenhadas : A.larg;
      if (!s.fraca && esp >= 5 && desenhadas <= 4000) {
        const grande = esp >= 16, raio = grande ? 3.5 : 1.8, cor = ctx.fillStyle;
        for (let i = i0; i <= i1; i++) {
          const x = xs[i], y = ys[i];
          if (y !== y || x !== x || x < v0 || x > v1) continue;
          const X = px(x), Y = py(y);
          if (grande) { ctx.fillStyle = LAV.tema.c("contorno"); ctx.beginPath(); ctx.arc(X, Y, raio + 2, 0, 6.2832); ctx.fill(); ctx.fillStyle = cor; }
          ctx.beginPath(); ctx.arc(X, Y, raio, 0, 6.2832); ctx.fill();
        }
      } else for (let k = 0; k < soltos.length; k += 2) { ctx.beginPath(); ctx.arc(soltos[k], soltos[k + 1], 1.8, 0, 6.2832); ctx.fill(); }
      return { n: desenhadas, denso: false };
    }
    // muitas amostras: por coluna de pixel, primeira -> minima -> maxima -> ultima (traco exato)
    let col = null, cmin = 0, cmax = 0, ult = 0, aberto = false, xa = 0;
    const fecha = () => { if (col !== null && cmin !== cmax) { ctx.lineTo(col, py(cmin)); ctx.lineTo(col, py(cmax)); ctx.lineTo(col, py(ult)); } };
    for (let i = i0; i <= i1; i++) {
      const x = xs[i], y = ys[i];
      if (y !== y || x !== x) { fecha(); col = null; aberto = false; continue; }
      if (aberto && x - xa > quebra) { fecha(); col = null; aberto = false; }
      const c = Math.round(px(x));
      if (c !== col) {
        fecha();
        if (aberto) ctx.lineTo(c, py(y)); else { ctx.moveTo(c, py(y)); ctx.lineTo(c + 0.01, py(y)); }
        aberto = true; col = c; cmin = cmax = ult = y;
      } else { if (y < cmin) cmin = y; if (y > cmax) cmax = y; ult = y; }
      xa = x; desenhadas++;
    }
    fecha();
    ctx.stroke();
    return { n: desenhadas, denso: true };
  }
  // Dispersao: todos os pontos do trecho visivel.
  _pontos(ctx, s, px, py, v0, v1) {
    const n = Math.min(s.xs.length, s.ys.length), xs = s.xs, ys = s.ys;
    let desenhados = 0;
    for (let i = 0; i < n; i++) {
      const x = xs[i], y = ys[i];
      if (x !== x || y !== y || x < v0 || x > v1) continue;
      ctx.fillRect(px(x) - 1.2, py(y) - 1.2, 2.4, 2.4); desenhados++;
    }
    return { n: desenhados, denso: false };
  }

  _desenharPorCima(ctx, k) {
    const T = LAV.tema, { A, v0, v1, px, py } = k;
    ctx.font = "11px system-ui, -apple-system, 'Segoe UI', sans-serif";
    ctx.save();
    ctx.beginPath(); ctx.rect(A.esq, 0, A.larg + 1, A.topo + A.alt + 1); ctx.clip();
    // trecho sendo escolhido com Shift+arrastar
    if (this.selecao) {
      const [a, b] = this.selecao;
      ctx.fillStyle = T.c("selecao"); ctx.fillRect(px(Math.min(a, b)), A.topo, Math.abs(px(b) - px(a)), A.alt);
    }
    // marcas A/B
    if (this.marcas.length && !this.dispersao) {
      if (this.marcas.length === 2) {
        const [a, b] = [Math.min(...this.marcas), Math.max(...this.marcas)];
        ctx.fillStyle = T.c("faixa"); ctx.fillRect(px(a), A.topo, px(b) - px(a), A.alt);
      }
      this.marcas.forEach((x, i) => {
        if (x < v0 || x > v1) return;
        const X = Math.round(px(x)) + 0.5;
        ctx.strokeStyle = ctx.fillStyle = T.c("acento"); ctx.lineWidth = 1;
        ctx.beginPath(); ctx.moveTo(X, A.topo); ctx.lineTo(X, A.topo + A.alt); ctx.stroke();
        ctx.beginPath(); ctx.roundRect(X - 7, A.topo - 1, 14, 14, 3); ctx.fill();
        ctx.fillStyle = T.atual === "claro" ? "#ffffff" : "#0b0b0b"; ctx.textAlign = "center"; ctx.font = "700 10px system-ui, sans-serif";
        ctx.fillText(i ? "B" : "A", X, A.topo + 10); ctx.textAlign = "left"; ctx.font = "11px system-ui, -apple-system, 'Segoe UI', sans-serif";
      });
      if (this.marcas.length === 2) {
        const txt = this._fmtDelta(this.marcas[1] - this.marcas[0]), w = ctx.measureText(txt).width + 14;
        const meio = (px(this.marcas[0]) + px(this.marcas[1])) / 2;
        const bx = Math.max(A.esq + 2, Math.min(A.esq + A.larg - w - 2, meio - w / 2));
        ctx.fillStyle = T.c("caixa"); ctx.beginPath(); ctx.roundRect(bx, A.topo + 16, w, 18, 5); ctx.fill();
        ctx.strokeStyle = T.c("caixaBorda"); ctx.stroke();
        ctx.fillStyle = T.c("caixaTexto"); ctx.fillText(txt, bx + 7, A.topo + 29);
      }
    }
    ctx.restore();
    if (this.dispersao) return this._marcadoresDispersao(ctx, k);
    const xc = this.cursor;
    if (xc === null || xc === undefined || xc < v0 || xc > v1) return;
    const cx = Math.round(px(xc)) + 0.5;
    ctx.strokeStyle = T.c("cursor"); ctx.lineWidth = 1;
    ctx.beginPath(); ctx.moveTo(cx, A.topo); ctx.lineTo(cx, A.topo + A.alt); ctx.stroke();
    // amostra mais proxima em cada serie (valor medido, nunca interpolado)
    const linhas = [];
    for (const s of k.vis) {
      if (s.fraca || !s.xs.length) continue;
      const i = LAV.Plot.maisProximo(s.xs, xc);
      const longe = i < 0 || (k.tempo && s.quebra > 0 && Math.abs(s.xs[i] - xc) > s.quebra);
      const y = longe ? NaN : s.ys[i];
      if (y === y) {
        const X = px(s.xs[i]), Y = py(y);
        if (Y >= A.topo - 4 && Y <= A.topo + A.alt + 4) {
          ctx.fillStyle = T.c("contorno"); ctx.beginPath(); ctx.arc(X, Y, 6, 0, 6.2832); ctx.fill();
          ctx.fillStyle = T.serie(s.cor); ctx.beginPath(); ctx.arc(X, Y, 4, 0, 6.2832); ctx.fill();
        }
      }
      const val = longe ? NaN : s.normalizado ? s.yOriginal?.[i] : y;
      linhas.push({ cor: T.serie(s.cor), nome: s.nome, valor: val === undefined || val !== val ? "—" : `${LAV.Plot.num(val, s.casas ?? 2)} ${s.unidadeReal ?? s.unidade ?? ""}`.trim() });
    }
    if (!this.mouse || !linhas.length) return; // a caixa de leitura so aparece no painel sob o ponteiro
    const forte = "600 12px system-ui, -apple-system, 'Segoe UI', sans-serif", fraca = "11px system-ui, -apple-system, 'Segoe UI', sans-serif";
    const cab = this._fmtX(xc, k.dx.passo / 100);
    ctx.font = forte; const wv = Math.max(...linhas.map((l) => ctx.measureText(l.valor).width));
    ctx.font = fraca; const wn = Math.max(...linhas.map((l) => ctx.measureText(l.nome).width)), wc = ctx.measureText(cab).width;
    const larg = Math.max(wc + 20, 10 + 16 + wv + 10 + wn + 10), alt = 24 + linhas.length * 17;
    const bx = cx + larg + 14 > A.esq + A.larg ? cx - larg - 10 : cx + 10;
    const by = Math.max(A.topo + 2, Math.min(A.topo + A.alt - alt - 2, (this.mouse.y ?? A.topo) - alt / 2));
    ctx.fillStyle = T.c("caixa"); ctx.strokeStyle = T.c("caixaBorda"); ctx.lineWidth = 1;
    ctx.beginPath(); ctx.roundRect(bx + 0.5, by + 0.5, larg, alt, 7); ctx.fill(); ctx.stroke();
    ctx.fillStyle = T.c("mudo"); ctx.fillText(cab, bx + 10, by + 16);
    linhas.forEach((l, i) => {
      const y = by + 34 + i * 17;
      ctx.strokeStyle = l.cor; ctx.lineWidth = 2.5; ctx.lineCap = "round";
      ctx.beginPath(); ctx.moveTo(bx + 10, y - 4); ctx.lineTo(bx + 20, y - 4); ctx.stroke();
      ctx.font = forte; ctx.fillStyle = T.c("caixaTexto"); ctx.fillText(l.valor, bx + 26, y);
      ctx.font = fraca; ctx.fillStyle = T.c("mudo"); ctx.fillText(l.nome, bx + 26 + wv + 10, y);
    });
  }

  _marcadoresDispersao(ctx, { px, py, vis }) {
    if (!this.marcadores) return;
    for (const s of vis) {
      const i = this.marcadores.get(s);
      if (i === undefined || i === null || i < 0) continue;
      const x = s.xs[i], y = s.ys[i];
      if (Number.isNaN(x) || Number.isNaN(y)) continue;
      ctx.strokeStyle = LAV.tema.c("destaque"); ctx.lineWidth = 2; ctx.beginPath(); ctx.arc(px(x), py(y), 6, 0, 7); ctx.stroke();
    }
  }
};
