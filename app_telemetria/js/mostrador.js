// =====================================================================================
// MOSTRADOR: instrumento de ponteiro em SVG (docs/REVISAO_2026-11.md, secao 4).
//   - varredura de 270 graus, NUMEROS em toda a circunferencia, divisoes maiores e menores
//   - faixas de estado finas (opcionais), agulha afilada com contrapeso, cubo metalico
//   - leitura digital EXATA embaixo (o valor medido, nunca interpolado nem suavizado)
//   - marcas de pico (min/max); tocar no mostrador zera os picos
//   - agulha em camada propria (transform: rotate, ~180 ms com leve ultrapassagem);
//     varredura de partida ao criar; respeita prefers-reduced-motion
//   - sem dado (null/NaN): agulha em repouso no minimo e leitura "—". Quem chama decide o que e
//     "velho" (o Dashboard passa null para dado com mais de 2 s).
//
//   const m = new LAV.Mostrador(div, { min: 0, max: 180, maior: 20, menores: 4, unidade: "km/h",
//     titulo: "VELOCIDADE", casas: 0, fator: 1, faixas: [{ de, ate, estado: "ok"|"aviso"|"erro" }],
//     interno: (v) => "0,52 g", centro: true /* espaco para conteudo no centro (ex.: marcha) */ });
//   m.definir(v); m.zerarPicos(); m.el (div raiz); m.centro (elemento do centro, se pedido)
// =====================================================================================
"use strict";

LAV.Mostrador = class {
  static VARREDURA = 270;
  static INICIO = 225; // graus (matematico): 225 = embaixo a esquerda; o fim e -45

  constructor(alvo, op) {
    this.op = { min: 0, max: 100, maior: 10, menores: 4, casas: 0, fator: 1, unidade: "", titulo: "", faixas: [], ...op };
    const o = this.op;
    this.picoMin = this.picoMax = null;
    this.calmo = matchMedia("(prefers-reduced-motion: reduce)").matches;
    const C = 100, R = 92;
    const f = (v) => Math.min(1, Math.max(0, (v - o.min) / (o.max - o.min)));
    const ang = (v) => ((LAV.Mostrador.INICIO - LAV.Mostrador.VARREDURA * f(v)) * Math.PI) / 180;
    const p = (v, r) => [C + r * Math.cos(ang(v)), C - r * Math.sin(ang(v))];
    const arco = (a, b, r) => {
      const [x0, y0] = p(a, r), [x1, y1] = p(b, r);
      return `M${x0.toFixed(2)} ${y0.toFixed(2)} A${r} ${r} 0 ${(f(b) - f(a)) * LAV.Mostrador.VARREDURA > 180 ? 1 : 0} 1 ${x1.toFixed(2)} ${y1.toFixed(2)}`;
    };
    this._f = f;

    const nMaior = Math.round((o.max - o.min) / o.maior);
    let marcas = "", numeros = "";
    for (let k = 0; k <= nMaior; k++) {
      const v = o.min + k * o.maior;
      const [a, b] = p(v, R - 13), [c, d] = p(v, R - 2);
      marcas += `<line class="maior" x1="${a.toFixed(2)}" y1="${b.toFixed(2)}" x2="${c.toFixed(2)}" y2="${d.toFixed(2)}"/>`;
      for (let m = 1; k < nMaior && m < o.menores; m++) {
        const w = v + (m * o.maior) / o.menores, [e, g] = p(w, R - 7), [h, i] = p(w, R - 2);
        marcas += `<line class="menor" x1="${e.toFixed(2)}" y1="${g.toFixed(2)}" x2="${h.toFixed(2)}" y2="${i.toFixed(2)}"/>`;
      }
      const [nx, ny] = p(v, R - 25), txt = +(v / o.fator).toFixed(3);
      numeros += `<text x="${nx.toFixed(1)}" y="${(ny + 4).toFixed(1)}">${String(txt).replace(".", ",")}</text>`;
    }
    const faixas = o.faixas.map((x) => `<path class="faixa ${x.estado}" d="${arco(x.de, x.ate, R - 0.5)}"/>`).join("");
    const id = "m" + Math.random().toString(36).slice(2, 8);

    this.el = alvo;
    alvo.classList.add("mostrador");
    alvo.innerHTML = `<svg viewBox="0 0 200 200" role="img" aria-label="${LAV.esc(o.titulo || o.unidade)}">
      <defs>
        <radialGradient id="${id}c" cx="38%" cy="32%" r="70%"><stop offset="0" stop-color="#d9d8d2"/><stop offset=".45" stop-color="#6d6c68"/><stop offset="1" stop-color="#1c1c1b"/></radialGradient>
        <linearGradient id="${id}a" x1="0" y1="0" x2="0" y2="1"><stop offset="0" class="ag1"/><stop offset="1" class="ag2"/></linearGradient>
      </defs>
      <circle class="face" cx="100" cy="100" r="98"/>
      <path class="trilho" d="${arco(o.min, o.max, R - 0.5)}"/>
      ${faixas}
      <g class="marcas">${marcas}</g>
      <g class="numeros">${numeros}</g>
      ${o.titulo ? `<text class="titulo" x="100" y="128">${LAV.esc(o.titulo)}</text>` : ""}
      ${o.fator !== 1 ? `<text class="fator" x="100" y="72">×${o.fator}</text>` : ""}
      <path class="pico min" d="M0 0"/><path class="pico max" d="M0 0"/>
      <g class="agulha" style="transform-origin:100px 100px">
        <path d="M100 ${100 - (R - 9)} L102.6 100 L101.8 ${100 + 22} L98.2 ${100 + 22} L97.4 100 Z" fill="url(#${id}a)"/>
        <circle cx="100" cy="${100 + 18}" r="4.2" class="contrapeso"/>
      </g>
      <circle cx="100" cy="100" r="9.5" fill="url(#${id}c)" class="cubo"/>
      <circle cx="97" cy="97" r="3" fill="#fff" opacity=".22"/>
      <text class="leitura" x="100" y="${o.interno ? 148 : 154}">—</text>
      <text class="unidade" x="100" y="${o.interno ? 162 : 170}">${LAV.esc(o.unidade)}</text>
      ${o.interno ? `<text class="interno" x="100" y="178"></text>` : ""}
    </svg>${o.centro ? '<div class="mostrador-centro"></div>' : ""}`;
    this.agulha = alvo.querySelector(".agulha");
    this.txt = alvo.querySelector(".leitura");
    this.txtInt = alvo.querySelector(".interno");
    this.picos = { min: alvo.querySelector(".pico.min"), max: alvo.querySelector(".pico.max") };
    this.centro = alvo.querySelector(".mostrador-centro");
    this._p = p;
    this._zerar = () => this.zerarPicos();
    alvo.addEventListener("click", this._zerar);
    this.valor = undefined;
    this._girar(o.min, false);
    if (!this.calmo) { // varredura de partida: vai ao fundo de escala e volta ao repouso
      this.agulha.classList.add("partida");
      requestAnimationFrame(() => {
        this._girar(o.max, false);
        setTimeout(() => { this._girar(this.valor ?? o.min, false); setTimeout(() => { if (!this.agulha) return; this.agulha.classList.remove("partida"); this._girar(this.valor ?? o.min); }, 460); }, 480);
      });
    }
  }

  _girar(v, _anim) { if (this.agulha) this.agulha.style.transform = `rotate(${-135 + LAV.Mostrador.VARREDURA * this._f(v)}deg)`; }

  _marcarPico(qual, v) {
    const [x, y] = this._p(v, 97), [x1, y1] = this._p(v, 91);
    const dx = x - x1, dy = y - y1, nx = -dy * 0.55, ny = dx * 0.55;
    this.picos[qual].setAttribute("d", `M${x1.toFixed(2)} ${y1.toFixed(2)} L${(x + nx).toFixed(2)} ${(y + ny).toFixed(2)} L${(x - nx).toFixed(2)} ${(y - ny).toFixed(2)} Z`);
  }

  // v = valor medido (numero) ou null/NaN (sem dado ou velho)
  definir(v) {
    if (!this.agulha) return; // destruido
    const ok = typeof v === "number" && Number.isFinite(v);
    if (ok ? v === this.valor : this.valor === null) return; // nada mudou: nao toca no DOM
    this.valor = ok ? v : null;
    const o = this.op;
    this.txt.textContent = ok ? v.toFixed(o.casas).replace(".", ",") : "—";
    if (this.txtInt) this.txtInt.textContent = ok ? o.interno(v) : "";
    this.el.classList.toggle("sem-dado", !ok);
    if (!this.agulha.classList.contains("partida")) this._girar(ok ? v : o.min);
    if (!ok) return;
    if (this.picoMin === null || v < this.picoMin) { this.picoMin = v; this._marcarPico("min", v); }
    if (this.picoMax === null || v > this.picoMax) { this.picoMax = v; this._marcarPico("max", v); }
  }

  zerarPicos() {
    this.picoMin = this.picoMax = null;
    this.picos.min.setAttribute("d", "M0 0"); this.picos.max.setAttribute("d", "M0 0");
    if (this.valor !== null && this.valor !== undefined) { const v = this.valor; this.valor = undefined; this.definir(v); }
  }

  destruir() { this.el.removeEventListener("click", this._zerar); this.agulha = null; }
};
