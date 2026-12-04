// =====================================================================================
// MAPA REAL (Leaflet, copia local em vendor/leaflet): fundo de ruas ou satelite e editor
// de rotas "tipo Google Maps".
//
//   Fundo e rota pelas ruas PRECISAM de internet (servicos publicos do OpenStreetMap):
//     - mapa: tile.openstreetmap.org (ruas) ou Esri World Imagery (satelite)
//     - rota: OSRM (router.project-osrm.org, servidor de demonstracao, perfil "driving":
//       respeita mao unica e rotatorias)
//     - busca: Nominatim
//   Sem internet: o mapa abre sem fundo, a rota vira linha reta entre os pontos (modo
//   "livre") e o app avisa. O app NUNCA depende disso para abrir ou analisar um ensaio.
// =====================================================================================
"use strict";

// Seletor de camadas com o MESMO icone do Leaflet (pilha de folhas, como no Google Maps), mas
// aberto por TOQUE: o L.control.layers abre ao passar o mouse e, na tela de toque do Pi, fechava
// antes de registrar a escolha (a camada nao trocava). Toque no icone abre; escolher troca e fecha;
// toque no mapa fecha.
LAV.SeletorCamadas = L.Control.extend({
  options: { position: "topright" },
  initialize(camadas, atual) { this.camadas = camadas; this.atual = atual; },
  onAdd(map) {
    const box = L.DomUtil.create("div", "leaflet-control-layers lav-camadas");
    box.innerHTML = `<a class="leaflet-control-layers-toggle" href="#" role="button" title="Camadas do mapa" aria-label="Camadas do mapa"></a>
      <section class="leaflet-control-layers-list">${Object.keys(this.camadas).map((n) => `<label><input type="radio" class="leaflet-control-layers-selector" name="lav-camada"
        value="${LAV.esc(n)}" ${n === this.atual ? "checked" : ""}> <span>${LAV.esc(n)}</span></label>`).join("")}</section>`;
    L.DomEvent.disableClickPropagation(box);
    L.DomEvent.disableScrollPropagation(box);
    const abrir = (sim) => box.classList.toggle("leaflet-control-layers-expanded", sim);
    L.DomEvent.on(box.querySelector("a"), "click", (e) => { L.DomEvent.preventDefault(e); abrir(true); });
    box.querySelectorAll("input").forEach((i) => L.DomEvent.on(i, "change", () => {
      const nova = this.camadas[i.value];
      if (i.value !== this.atual && nova) {
        map.removeLayer(this.camadas[this.atual]);
        nova.addTo(map);
        nova.bringToBack();
        this.atual = i.value;
        LAV.prefs.salvar("mapa.camada", i.value);
      }
      abrir(false);
    }));
    this._fechar = () => abrir(false);
    map.on("click movestart", this._fechar);
    return box;
  },
  onRemove(map) { map.off("click movestart", this._fechar); },
});

LAV.MapaReal = class {
  static CAMADAS = {
    "Ruas (OpenStreetMap)": ["https://tile.openstreetmap.org/{z}/{x}/{y}.png", { maxZoom: 19, attribution: "© colaboradores do OpenStreetMap" }],
    "Satélite (Esri)": ["https://server.arcgisonline.com/ArcGIS/rest/services/World_Imagery/MapServer/tile/{z}/{y}/{x}", { maxZoom: 19, attribution: "Imagens © Esri, Maxar, Earthstar Geographics" }],
  };
  static CENTRO_PADRAO = [-26.2365, -48.8848]; // UFSC Joinville (Perini Business Park)

  constructor(div, op = {}) {
    this.aviso = op.aviso || (() => {});
    this.map = L.map(div, { zoomControl: true, attributionControl: true }).setView(op.centro || LAV.MapaReal.CENTRO_PADRAO, op.zoom || 16);
    const camadas = {};
    let falhas = 0;
    for (const [nome, [url, o]] of Object.entries(LAV.MapaReal.CAMADAS)) {
      camadas[nome] = L.tileLayer(url, o).on("tileerror", () => { if (++falhas === 3) this.aviso("Sem internet: o fundo do mapa não carregou. Percursos e traçados continuam aparecendo."); });
    }
    const pref = LAV.prefs.ler("mapa.camada", "Ruas (OpenStreetMap)");
    (camadas[pref] || Object.values(camadas)[0]).addTo(this.map);
    new LAV.SeletorCamadas(camadas, camadas[pref] ? pref : Object.keys(camadas)[0]).addTo(this.map);
    L.control.scale({ imperial: false }).addTo(this.map);
    this.grupoFundo = L.layerGroup().addTo(this.map); // ensaios e tracados de referencia
    const ro = new ResizeObserver(() => this.map.invalidateSize()); // tela/painel mudou de tamanho
    ro.observe(div);
    this.map.on("unload", () => ro.disconnect()); // mapa removido (troca de tela)
    LAV.MapaReal.ativo = this; // acesso para testes/depuracao no console
  }

  // percursos de ensaios (lat/lon com NaN) e tracado salvo, so para referencia
  referencias({ trilhas = [], tracado = null }, enquadrar = true) {
    this.grupoFundo.clearLayers();
    const limites = [];
    if (tracado?.pontos?.length > 1) {
      L.polyline(tracado.pontos, { color: "#ffffff", weight: 9, opacity: 0.35 }).addTo(this.grupoFundo);
      const pl = L.polyline(tracado.pontos, { color: "#ff5722", weight: 3 }).bindTooltip(LAV.esc(tracado.nome)).addTo(this.grupoFundo);
      limites.push(pl.getBounds());
      const lg = tracado.pontos[tracado.largada || 0];
      if (lg) L.circleMarker(lg, { radius: 7, color: "#000", fillColor: "#fff", fillOpacity: 1, weight: 2 }).bindTooltip("largada").addTo(this.grupoFundo);
    }
    for (const t of trilhas) {
      const pts = [];
      const passo = Math.max(1, Math.floor(t.lat.length / 5000));
      for (let i = 0; i < t.lat.length; i += passo) if (!Number.isNaN(t.lat[i]) && !Number.isNaN(t.lon[i])) pts.push([t.lat[i], t.lon[i]]);
      if (pts.length > 1) limites.push(L.polyline(pts, { color: LAV.tema.serie(t.cor), weight: 2, opacity: 0.9 }).bindTooltip(LAV.esc(t.nome)).addTo(this.grupoFundo).getBounds());
    }
    // maxZoom: um tracado pequeno (ex.: o "oito" do estacionamento) nao deve levar ao zoom maximo
    if (enquadrar && limites.length) this.map.fitBounds(limites.reduce((a, b) => a.extend(b)), { padding: [16, 16], maxZoom: 17 });
  }

  async buscar(texto) {
    const r = await fetch(`https://nominatim.openstreetmap.org/search?format=json&limit=1&countrycodes=br&q=${encodeURIComponent(texto)}`);
    const j = await r.json();
    if (!j.length) throw new Error("endereço não encontrado");
    this.map.setView([+j[0].lat, +j[0].lon], 17);
    return j[0].display_name;
  }
};

// ---------------- editor de rota ----------------
LAV.EditorRota = class {
  constructor(mapaReal, { aoMudar }) {
    this.m = mapaReal; this.map = mapaReal.map;
    this.aoMudar = aoMudar || (() => {});
    this.pontos = [];       // marcadores (pontos de passagem)
    this.modo = "ruas";     // "ruas" (OSRM) | "livre" (linha reta)
    this.geometria = [];    // [[lat,lon],...] da rota calculada
    this.distancia = 0;
    this.fonte = "";
    this.linha = L.polyline([], { color: "#2196f3", weight: 5 }).addTo(this.map);
    this.ativo = true;
    this._seq = 0;
    this.map.on("click", (e) => { if (this.ativo) this.adicionar(e.latlng); });
  }
  _icone(k, total) {
    const rot = k === 0 ? "A" : k === total - 1 ? "B" : String(k);
    const cor = k === 0 ? "#69f0ae" : k === total - 1 ? "#ef5350" : "#ffeb3b";
    return L.divIcon({ className: "", iconSize: [24, 24], iconAnchor: [12, 12],
      html: `<div style="width:24px;height:24px;border-radius:50%;background:${cor};color:#000;font:700 12px system-ui;display:flex;align-items:center;justify-content:center;border:2px solid #000">${rot}</div>` });
  }
  _reicones() { this.pontos.forEach((mk, k) => mk.setIcon(this._icone(k, this.pontos.length))); }
  adicionar(latlng, recalcular = true) {
    const mk = L.marker(latlng, { draggable: true, icon: this._icone(this.pontos.length, this.pontos.length + 1) }).addTo(this.map);
    mk.on("dragend", () => this.recalcular());
    mk.on("contextmenu", () => { this.remover(mk); }); // botao direito remove o ponto
    this.pontos.push(mk);
    this._reicones();
    if (recalcular) this.recalcular();
  }
  remover(mk) { this.map.removeLayer(mk); this.pontos = this.pontos.filter((p) => p !== mk); this._reicones(); this.recalcular(); }
  desfazer() { const mk = this.pontos.at(-1); if (mk) this.remover(mk); }
  limpar() { this.pontos.forEach((mk) => this.map.removeLayer(mk)); this.pontos = []; this.recalcular(); }
  fecharCircuito() { if (this.pontos.length >= 2) this.adicionar(this.pontos[0].getLatLng()); }
  definirModo(m) { this.modo = m; this.recalcular(); }
  carregar(t) {
    this.limpar();
    (t.waypoints || []).forEach((p) => this.adicionar(L.latLng(p[0], p[1]), false));
    this.modo = t.modo || "livre";
    this.recalcular();
  }
  waypoints() { return this.pontos.map((mk) => { const p = mk.getLatLng(); return [+p.lat.toFixed(7), +p.lng.toFixed(7)]; }); }

  async recalcular() {
    const seq = ++this._seq;
    const wp = this.waypoints();
    let geo = wp, dist = 0, fonte = "linha reta entre os pontos", aviso = "";
    if (wp.length >= 2 && this.modo === "ruas") {
      try {
        const coords = wp.map(([la, lo]) => `${lo},${la}`).join(";");
        const ctrl = new AbortController(); setTimeout(() => ctrl.abort(), 8000);
        const r = await fetch(`https://router.project-osrm.org/route/v1/driving/${coords}?overview=false&steps=true&geometries=geojson`, { signal: ctrl.signal });
        const j = await r.json();
        if (j.code !== "Ok") throw new Error(j.message || j.code);
        // Ponto marcado fora de uma via do mapa (ex.: estacionamento interno do campus, que nao
        // esta no grafo de ruas): liga o ponto a via mais proxima com linha reta, em vez de
        // "teleportar" o inicio/fim para a rua.
        const snap = j.waypoints.map((w) => ({ p: [w.location[1], w.location[0]], d: w.distance }));
        geo = [];
        let retas = 0;
        j.routes[0].legs.forEach((leg, k) => {
          if (snap[k].d > 15) { geo.push(wp[k]); retas++; }
          for (const st of leg.steps) for (const [lo, la] of st.geometry.coordinates) geo.push([la, lo]);
          if (snap[k + 1].d > 15) { geo.push(wp[k + 1]); if (k === j.routes[0].legs.length - 1) retas++; }
        });
        fonte = "rota pelas ruas (OSRM / OpenStreetMap, perfil carro)" + (retas ? ` + ${retas} ligação(ões) em linha reta até pontos fora das vias` : "");
      } catch (e) {
        aviso = `Rota pelas ruas indisponível (${e.name === "AbortError" ? "sem resposta" : e.message}). Mostrando linha reta.`;
      }
    }
    if (seq !== this._seq) return; // chegou resposta de um pedido antigo
    if (!dist) for (let i = 1; i < geo.length; i++) dist += LAV.sessoes.haversine(geo[i - 1][0], geo[i - 1][1], geo[i][0], geo[i][1]);
    this.geometria = geo; this.distancia = dist; this.fonte = fonte;
    this.linha.setLatLngs(geo);
    this.aoMudar({ pontos: wp.length, distancia: dist, fonte, aviso });
  }

  // tracado pronto para salvar (pontos reamostrados a cada ~5 m)
  tracado(nome) {
    const g = this.geometria;
    if (g.length < 2) return null;
    const pontos = [g[0]];
    let acum = 0;
    for (let i = 1; i < g.length; i++) {
      acum += LAV.sessoes.haversine(g[i - 1][0], g[i - 1][1], g[i][0], g[i][1]);
      if (acum >= 5 || i === g.length - 1) { pontos.push(g[i]); acum = 0; }
    }
    return { nome, pontos, waypoints: this.waypoints(), modo: this.modo, largada: 0, comprimento: this.distancia,
      origem: `${this.fonte}, ${this.pontos.length} pontos marcados no mapa`, gpsValido: null, saltos: 0 };
  }
  destruir() { this.ativo = false; this.limpar(); this.map.removeLayer(this.linha); }
};
