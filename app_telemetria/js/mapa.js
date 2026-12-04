// =====================================================================================
// MAPA: percurso GPS em canvas, OFFLINE (sem mapa de fundo, sem internet).
// Projecao local equiretangular em metros, barra de escala e seta do norte.
//   m.definir({ trilhas:[{nome,cor,lat,lon}], tracado:{pontos:[[lat,lon],...], largada} })
//   m.marcadores = [{ trilha, i }]   // posicao do cursor em cada trilha
//   aoApontar(trilha, i)            // mouse sobre o percurso -> cursor dos graficos
// Roda = zoom, arrastar = mover, duplo clique = enquadrar.
// Mapa de fundo online (OSM) fica para depois, como camada opcional.
// =====================================================================================
"use strict";

LAV.Mapa = class {
  constructor(canvas, op = {}) {
    this.canvas = canvas; this.ctx = canvas.getContext("2d");
    this.aoApontar = op.aoApontar || null;
    this.trilhas = []; this.tracado = null; this.marcadores = [];
    this.centro = null; this.escala = null; // escala = px por metro
    this.sujo = true;
    this._ligar();
    new ResizeObserver(() => (this.sujo = this.baseSuja = true)).observe(canvas);
  }
  definir({ trilhas = [], tracado = null }, manter = false) {
    this.trilhas = trilhas; this.tracado = tracado;
    if (!manter || !this.centro) this.enquadrar();
    this.sujo = this.baseSuja = true;
  }
  _limites() {
    let a = Infinity, b = -Infinity, c = Infinity, d = -Infinity;
    const add = (la, lo) => { if (Number.isNaN(la) || Number.isNaN(lo)) return; if (la < a) a = la; if (la > b) b = la; if (lo < c) c = lo; if (lo > d) d = lo; };
    for (const t of this.trilhas) for (let i = 0; i < t.lat.length; i++) add(t.lat[i], t.lon[i]);
    if (this.tracado) for (const [la, lo] of this.tracado.pontos) add(la, lo);
    return Number.isFinite(a) ? { la0: a, la1: b, lo0: c, lo1: d } : null;
  }
  enquadrar() {
    const L = this._limites();
    if (!L) { this.centro = null; return; }
    this.centro = [(L.la0 + L.la1) / 2, (L.lo0 + L.lo1) / 2];
    this.ref = this.centro.slice();
    const r = this.canvas.getBoundingClientRect();
    const [x0, y0] = this._m(L.la0, L.lo0), [x1, y1] = this._m(L.la1, L.lo1);
    const larg = Math.max(20, Math.abs(x1 - x0)), alt = Math.max(20, Math.abs(y1 - y0));
    this.escala = 0.85 * Math.min((r.width || 300) / larg, (r.height || 300) / alt);
    this.desloc = [0, 0];
    this.sujo = this.baseSuja = true;
  }
  // lat/lon -> metros (x leste, y norte) em torno da referencia
  _m(la, lo) {
    const k = Math.PI / 180, R = 6371000;
    return [(lo - this.ref[1]) * k * R * Math.cos(this.ref[0] * k), (la - this.ref[0]) * k * R];
  }
  _px(la, lo) {
    const r = this.canvas.getBoundingClientRect();
    const [x, y] = this._m(la, lo);
    return [r.width / 2 + this.desloc[0] + x * this.escala, r.height / 2 + this.desloc[1] - y * this.escala];
  }
  _ligar() {
    const c = this.canvas;
    c.style.touchAction = "none";
    let arr = null;
    c.addEventListener("wheel", (e) => {
      if (!this.centro) return;
      e.preventDefault();
      const f = e.deltaY < 0 ? 1.25 : 0.8, r = c.getBoundingClientRect();
      const mx = e.offsetX - r.width / 2 - this.desloc[0], my = e.offsetY - r.height / 2 - this.desloc[1];
      this.desloc[0] -= mx * (f - 1); this.desloc[1] -= my * (f - 1);
      this.escala *= f; this.sujo = this.baseSuja = true;
    }, { passive: false });
    c.addEventListener("pointerdown", (e) => { try { c.setPointerCapture(e.pointerId); } catch { /* */ } arr = { x: e.offsetX, y: e.offsetY, d: [...(this.desloc || [0, 0])] }; });
    c.addEventListener("pointermove", (e) => {
      if (!this.centro) return;
      if (arr) { this.desloc = [arr.d[0] + e.offsetX - arr.x, arr.d[1] + e.offsetY - arr.y]; this.sujo = this.baseSuja = true; return; }
      if (!this.aoApontar) return;
      // ponto mais proximo do mouse (ate 25 px)
      let melhor = null, dmin = 625;
      this.trilhas.forEach((t, k) => {
        const passo = Math.max(1, Math.floor(t.lat.length / 4000));
        for (let i = 0; i < t.lat.length; i += passo) {
          if (Number.isNaN(t.lat[i])) continue;
          const [x, y] = this._px(t.lat[i], t.lon[i]), d = (x - e.offsetX) ** 2 + (y - e.offsetY) ** 2;
          if (d < dmin) { dmin = d; melhor = [k, i]; }
        }
      });
      if (melhor) this.aoApontar(...melhor);
    });
    const soltar = () => (arr = null);
    c.addEventListener("pointerup", soltar); c.addEventListener("pointercancel", soltar);
    c.addEventListener("dblclick", () => this.enquadrar());
  }
  // Duas camadas: percursos/escala num canvas guardado (refeito so com zoom/arrasto/dados);
  // marcadores do cursor por cima a cada movimento.
  desenhar() {
    if (!this.sujo) return;
    this.sujo = false;
    const r = this.canvas.getBoundingClientRect(), dpr = window.devicePixelRatio || 1;
    const W = Math.round(r.width * dpr), H = Math.round(r.height * dpr);
    if (this.canvas.width !== W || this.canvas.height !== H) { this.canvas.width = W; this.canvas.height = H; this.baseSuja = true; }
    if (this.baseSuja || !this._base) {
      this._base ||= document.createElement("canvas");
      this._base.width = W; this._base.height = H;
      const b = this._base.getContext("2d");
      b.setTransform(dpr, 0, 0, dpr, 0, 0);
      this._desenharBase(b, r);
      this.baseSuja = false;
    }
    const ctx = this.ctx;
    ctx.setTransform(1, 0, 0, 1, 0, 0);
    ctx.clearRect(0, 0, W, H);
    ctx.drawImage(this._base, 0, 0);
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    if (!this.centro) return;
    for (const { trilha, i } of this.marcadores) {
      const t = this.trilhas[trilha];
      if (!t || i === null || Number.isNaN(t.lat[i])) continue;
      const [x, y] = this._px(t.lat[i], t.lon[i]);
      ctx.fillStyle = LAV.tema.serie(t.cor); ctx.strokeStyle = LAV.tema.c("contorno"); ctx.lineWidth = 2;
      ctx.beginPath(); ctx.arc(x, y, 6, 0, 7); ctx.fill(); ctx.stroke();
    }
  }
  _desenharBase(ctx, r) {
    ctx.clearRect(0, 0, r.width, r.height);
    ctx.font = "11px system-ui, sans-serif";
    if (!this.centro) {
      ctx.fillStyle = LAV.tema.c("vazio"); ctx.textAlign = "center";
      ctx.fillText("sem posições GPS válidas", r.width / 2, r.height / 2); ctx.textAlign = "left";
      return;
    }
    // tracado de referencia (largo, cinza)
    if (this.tracado?.pontos?.length > 1) {
      ctx.strokeStyle = LAV.tema.c("tracadoFundo"); ctx.lineWidth = 10; ctx.lineJoin = ctx.lineCap = "round";
      ctx.beginPath();
      this.tracado.pontos.forEach(([la, lo], i) => { const [x, y] = this._px(la, lo); i ? ctx.lineTo(x, y) : ctx.moveTo(x, y); });
      ctx.stroke();
      const lg = this.tracado.pontos[this.tracado.largada || 0];
      if (lg) { const [x, y] = this._px(...lg); ctx.fillStyle = LAV.tema.c("destaque"); ctx.fillRect(x - 6, y - 2, 12, 4); ctx.fillText("largada", x + 8, y + 4); }
    }
    // trilhas (percursos gravados)
    ctx.lineWidth = 2;
    for (const t of this.trilhas) {
      ctx.strokeStyle = LAV.tema.serie(t.cor); ctx.beginPath();
      let aberto = false, ult = null;
      const passo = Math.max(1, Math.floor(t.lat.length / 20000));
      for (let i = 0; i < t.lat.length; i += passo) {
        if (Number.isNaN(t.lat[i]) || Number.isNaN(t.lon[i])) { aberto = false; continue; }
        const [x, y] = this._px(t.lat[i], t.lon[i]);
        if (ult && Math.abs(x - ult[0]) < 0.5 && Math.abs(y - ult[1]) < 0.5) continue;
        aberto ? ctx.lineTo(x, y) : ctx.moveTo(x, y); aberto = true; ult = [x, y];
      }
      ctx.stroke();
    }
    // escala
    const alvo = 100 / this.escala, pot = 10 ** Math.floor(Math.log10(alvo));
    const m = [1, 2, 5, 10].map((k) => k * pot).find((v) => v >= alvo) || alvo;
    const lpx = m * this.escala;
    ctx.strokeStyle = ctx.fillStyle = LAV.tema.c("texto"); ctx.lineWidth = 2;
    ctx.beginPath(); ctx.moveTo(12, r.height - 14); ctx.lineTo(12 + lpx, r.height - 14); ctx.stroke();
    ctx.fillText(m >= 1000 ? `${m / 1000} km` : `${m} m`, 12, r.height - 20);
    // norte
    ctx.beginPath(); ctx.moveTo(r.width - 18, 10); ctx.lineTo(r.width - 24, 26); ctx.lineTo(r.width - 12, 26); ctx.closePath(); ctx.fill();
    ctx.fillText("N", r.width - 22, 38);
  }
};
