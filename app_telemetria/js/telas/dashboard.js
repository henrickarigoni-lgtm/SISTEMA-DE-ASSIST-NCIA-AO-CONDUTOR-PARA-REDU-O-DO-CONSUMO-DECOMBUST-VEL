// =====================================================================================
// DASHBOARD: painel de instrumentos em TRES VISTAS (docs/REVISAO_2026-11.md, secao 4).
//   Pilotagem: mapa de navegacao + INICIAR LOG | velocimetro 0-180 com marcha e luzes de troca |
//              consumo e freio
//   Dinamica:  acelerometros X, Y, Z (m/s² fora, g dentro), inclinacao (roll), dispersao X×Y bruta
//   Motor:     rotacao (×1000), MAP (kPa), largura do bico (ms) e leituras de temperatura, tensao...
// Replay/falhas/voltas (motor, chat 2.1) ficam recolhidos em "Replay e simulação".
//
// Regras (achados da revisao):
//   11 dado com mais de VELHO_S (2 s) = sem dado: leitura "—" e agulha em repouso
//   12 INICIAR LOG grava as AMOSTRAS NOVAS de cada canal no horario delas (registro bruto), nao
//      o ultimo valor repetido a 10 Hz
//   13 NaN/ausente: agulha volta ao repouso (LAV.Mostrador)
//   14 consumo medio integra no tempo do DADO (replay acelerado conta x velocidade; pausado = 0)
// Nada inventado: consumo so aparece com vazao do bico e curva de tempo morto cadastradas em
// Caracterizacao -> Moto. Densidade da gasolina = literatura.
//
// Mapa de navegacao (como o Google Maps): zoom de rua, frente para cima (gira pelo rumo do GPS),
// seta fixa a 72% da altura, rota em azul. O Leaflet nao gira: o mapa fica num quadrado maior que o
// quadro, centrado na seta, e o quadrado inteiro gira por CSS (sem arrasto/zoom: so exibicao).
// =====================================================================================
"use strict";

LAV.telas.dashboard = (() => {
  const DENS_GASOLINA = 0.745; // kg/L (literatura; gasolina C brasileira ~0,74-0,76)
  const G = 9.80665;
  const VELHO_S = 2;
  const JANELA_CURVA_CONSUMO_S = 60;
  const ZOOM_NAV = 18, SETA_Y = 0.72, RUMO_MIN_M = 3;
  const VISTAS = [["pilotagem", "Pilotagem"], ["dinamica", "Dinâmica"], ["motor", "Motor"]];
  const C = {
    vel: ["abs_v_tras", "abs_v_veic", "veloc"], // 01/12: Hall fora (nao validado; pulsos espurios davam velocidade fantasma)
    rpm: ["rpm_motor", "rpm_bico"],
    ti: ["bico_largura_ms", "inj_ecu_ms"],
    periodo: ["bico_periodo_ms"],
    tensao: ["tensao_bat"],
    marcha: ["marcha"],
    carga: ["acelerador", "punho_acel"],
    freio: ["termopar1"],
  };
  // dado valido e recente (achado 11)
  const atual = (id) => { const u = LAV.vivo.ultimo(id); return u && Number.isFinite(u.v) && u.idade_s <= VELHO_S ? { ...u, id } : null; };
  const PRIMEIRO = (ids) => { for (const id of ids) { const u = atual(id); if (u) return u; } return null; };
  let el = null, vista = LAV.prefs.ler("dash.vista", "pilotagem"), nav = null, inst = {}, tQ = 0, versao = -1, voltasRes = null;
  let acum = { comb_g: 0, dist_km: 0, t: null }; // media desde que a tela abriu (ou desde o inicio do log)
  let curvaConsumo = [];
  let log = null;

  const fmtT = (s) => `${Math.floor(s / 60)}:${String(Math.floor(s % 60)).padStart(2, "0")}`;
  const num = (v, c = 1) => (v === null || v === undefined || !Number.isFinite(v) ? "—" : v.toFixed(c).replace(".", ","));
  const sessaoSel = () => LAV.sessoes.obter(el.querySelector("#rp-sessao")?.value);
  const motoItem = (id) => LAV.armazem.ativo("moto")?.valores[id] || null;
  const moto = (id) => { const v = motoItem(id)?.valor; return v === "" || v === undefined ? null : v; };

  // ---------------- consumo ----------------
  // vazao (g/s) = q_estatica (mL/min) x densidade (g/mL) / 60 x (ti - t_morto(V)) / periodo
  // [1 injecao a cada 2 voltas; curva generica e estimativa devem permanecer identificadas]
  function consumo() {
    const qItem = motoItem("inj_vazao"), tmItem = motoItem("inj_tmorto");
    const q = qItem?.valor ?? null, curva = tmItem?.valor ?? null;
    const ti = PRIMEIRO(C.ti), per = PRIMEIRO(C.periodo), rpm = PRIMEIRO(C.rpm), V = PRIMEIRO(C.tensao), vel = PRIMEIRO(C.vel);
    const t = Math.max(0, ...[ti, per, rpm, V, vel].map((u) => u?.t).filter(Number.isFinite));
    if (q === null) return { falta: "cadastre a vazão do bico (Caracterização → Moto)" };
    if (LAV.pontosTabela(curva) < 2) return { falta: "cadastre a curva de tempo morto (Caracterização → Moto)" };
    if (!ti) return { falta: "sem largura do pulso do bico" };
    const periodo = per ? per.v : rpm && rpm.v > 0 ? 120000 / rpm.v : null;
    if (!periodo) return { falta: "sem rotação nem período do bico" };
    if (!V) return { falta: "sem tensão da bateria (tempo morto depende dela)" };
    const tm = LAV.interpTabela(curva, V.v)?.valor;
    const gs = (Number(q) * DENS_GASOLINA / 60) * Math.max(0, ti.v - tm) / periodo;
    const lh = (gs * 3600) / 1000 / DENS_GASOLINA;
    const sim = [ti, rpm, V, vel, per].some((u) => u?.simulado);
    const fonteTm = String(tmItem?.fonte || "").toLowerCase();
    const generica = qItem?.origem === "estimado" || fonteTm.includes("genérica") || fonteTm.includes("generica");
    return { gs, lh, l100: vel && vel.v >= 5 ? (lh / vel.v) * 100 : null, vel: vel?.v ?? null, sim, generica, t };
  }
  // escala do tempo do dado em relacao ao relogio (achado 14)
  const escalaTempo = () => { const e = LAV.replay.estado(); return !e.ativo ? 1 : e.pausado || e.fim ? 0 : e.velocidade; };

  // ---------------- mapa de navegacao ----------------
  function criarNav(box) {
    const giro = box.querySelector(".dash-nav-giro"), div = box.querySelector(".dash-nav-mapa");
    const map = L.map(div, { zoomControl: false, attributionControl: false, dragging: false, touchZoom: false, scrollWheelZoom: false,
      doubleClickZoom: false, boxZoom: false, keyboard: false, tap: false, zoomSnap: 0.25, fadeAnimation: false })
      .setView(LAV.MapaReal.CENTRO_PADRAO, ZOOM_NAV);
    const pref = LAV.prefs.ler("mapa.camada", "Ruas (OpenStreetMap)");
    const [url, o] = LAV.MapaReal.CAMADAS[pref] || Object.values(LAV.MapaReal.CAMADAS)[0];
    L.tileLayer(url, { ...o, keepBuffer: 4 }).addTo(map);
    const n = { box, giro, map, rumo: 0, giroAtual: 0, pos: null, ancora: null, rota: null, rastro: L.polyline([], { color: "#1967d2", weight: 6, opacity: 0.85 }).addTo(map) };
    const t = LAV.armazem.ativo("tracado");
    if (t?.pontos?.length > 1) { // rota no estilo do Google: contorno escuro + miolo azul
      L.polyline(t.pontos, { color: "#0b4fb3", weight: 13, opacity: 0.9, lineCap: "round", lineJoin: "round" }).addTo(map);
      n.rota = L.polyline(t.pontos, { color: "#4d90fe", weight: 8, lineCap: "round", lineJoin: "round" }).addTo(map);
    }
    const ajustar = () => { // quadrado que cobre o quadro inteiro girando em volta da seta
      const w = box.clientWidth, h = box.clientHeight; if (!w || !h) return;
      const px = w / 2, py = h * SETA_Y, r = Math.ceil(Math.hypot(Math.max(px, w - px), Math.max(py, h - py))) + 24;
      Object.assign(giro.style, { width: 2 * r + "px", height: 2 * r + "px", left: px - r + "px", top: py - r + "px" });
      map.invalidateSize(false);
      if (n.pos) map.setView(n.pos, ZOOM_NAV, { animate: false });
      else if (n.rota) map.fitBounds(n.rota.getBounds(), { padding: [Math.max(0, r - w / 2) + 12, Math.max(0, r - h / 2) + 12], animate: false });
    };
    n.ro = new ResizeObserver(ajustar); n.ro.observe(box);
    ajustar();
    return n;
  }
  function posNav(la, lo) {
    const n = nav; if (!n) return;
    const p = [la, lo];
    if (n.pos && n.pos[0] === la && n.pos[1] === lo) return;
    if (!n.ancora) n.ancora = p;
    const d = LAV.sessoes.haversine(n.ancora[0], n.ancora[1], la, lo);
    if (d >= RUMO_MIN_M) { // rumo do GPS (so com deslocamento real; parado mantem o ultimo)
      const f1 = (n.ancora[0] * Math.PI) / 180, f2 = (la * Math.PI) / 180, dl = ((lo - n.ancora[1]) * Math.PI) / 180;
      n.rumo = (Math.atan2(Math.sin(dl) * Math.cos(f2), Math.cos(f1) * Math.sin(f2) - Math.sin(f1) * Math.cos(f2) * Math.cos(dl)) * 180) / Math.PI;
      n.ancora = p;
      n.giroAtual += ((-n.rumo - n.giroAtual + 540) % 360) - 180; // caminho mais curto (sem dar a volta inteira)
      n.giro.style.transform = `rotate(${n.giroAtual}deg)`;
      n.box.querySelector(".dash-bussola").style.transform = `rotate(${n.giroAtual}deg)`;
    }
    const primeira = !n.pos;
    n.pos = p;
    n.box.classList.add("com-gps");
    n.map.setView(p, ZOOM_NAV, { animate: !primeira, duration: 0.45, easeLinearity: 1 });
    if (!n.rota) { n.rastro.addLatLng(p); const pts = n.rastro.getLatLngs(); if (pts.length > 600) n.rastro.setLatLngs(pts.slice(-600)); }
  }

  // ---------------- estrutura ----------------
  function controlesReplay() {
    const ss = LAV.sessoes.lista.filter((s) => s.id !== "aovivo");
    const vel = LAV.replay.VELOCIDADES.map((v) => `<option value="${v}" ${v === 1 ? "selected" : ""}>${v}×</option>`).join("");
    const cen = Object.entries(LAV.falhas.CENARIOS).map(([id, c]) => `<option value="${id}">${LAV.esc(c.nome)}</option>`).join("");
    return `<details class="dash-replay"><summary>Replay e simulação <span id="rp-estado" class="pequeno"></span></summary>
      <div class="linha" style="margin-top:6px">
        <select id="rp-sessao">${ss.length ? ss.map((s) => `<option value="${s.id}">${LAV.esc(s.nome)}</option>`).join("") : "<option value=''>— carregue um registro em Ensaios —</option>"}</select>
        <button id="rp-play" title="tocar">▶</button><button id="rp-pausa" title="pausar">❚❚</button><button id="rp-parar" title="parar">■</button>
        <select id="rp-vel">${vel}</select><label><input type="checkbox" id="rp-laco"> laço</label>
        <select id="rp-falha"><option value="">sem falhas</option>${cen}</select>
        <button id="vt-dividir">Dividir em voltas</button><span id="vt-res" class="pequeno"></span>
      </div></details>`;
  }

  const leituraHTML = (id, rotulo, unidade) => `<div class="dash-leitura" data-l="${id}"><small>${rotulo}</small><b>—</b><span>${unidade}</span></div>`;

  function corpo() {
    if (vista === "dinamica") return `<div class="dash dash-dinamica">
        <div class="dash-inst" id="i-ax"></div><div class="dash-inst" id="i-ay"></div><div class="dash-inst" id="i-az"></div>
        <div class="dash-inst" id="i-roll"></div>
        <div class="dash-quadro dash-disp"><div class="dash-rot">DISPERSÃO X × Y · últimos 5 s · bruto</div><canvas id="disp"></canvas><div class="dash-nota" id="disp-n"></div></div>
      </div>`;
    if (vista === "motor") return `<div class="dash dash-motor">
        <div class="dash-inst" id="i-rpm"></div>
        <div class="dash-analogo"><small id="dash-map-fonte">MAP · ESP32 ANALÓGICO</small><div class="dash-inst" id="i-map"></div></div>
        <div class="dash-analogo"><small id="dash-bico-fonte">BICO · ESP32 ANALÓGICO</small><div class="dash-inst" id="i-bico"></div></div>
        <div class="dash-leituras">
          ${leituraHTML("temp_motor", "MOTOR", "°C")}${leituraHTML("temp_ar", "AR ADMITIDO", "°C")}${leituraHTML("temp_oleo", "ÓLEO", "°C")}
          ${leituraHTML("tensao_bat", "BATERIA", "V")}${leituraHTML("acelerador", "ACELERADOR", "%")}${leituraHTML("bico_duty_pct", "DUTY DO BICO", "%")}
        </div>
      </div>`;
    return `<div class="dash dash-pilotagem">
        <section class="dash-quadro dash-mapa">
          <div class="dash-rot">MAPA</div>
          <div class="dash-nav" id="dash-nav">
            <div class="dash-nav-giro"><div class="dash-nav-mapa"></div></div>
            <svg class="dash-seta" viewBox="0 0 40 46"><path d="M20 3 L35 41 L20 32 L5 41 Z" fill="#1a73e8" stroke="#fff" stroke-width="3" stroke-linejoin="round"/></svg>
            <div class="dash-bussola" title="norte"><span>N</span></div>
            <div class="dash-nav-sem">aguardando GPS</div>
            <div class="dash-nav-cred">© OpenStreetMap</div>
          </div>
          <button id="dash-log" class="dash-log"><span class="dash-led"></span><span id="dash-log-txt">INICIAR LOG</span></button>
        </section>
        <section class="dash-quadro dash-velo">
          <div class="dash-luzes" id="dash-luzes" title="luzes de troca: referência = rotação de potência máxima do perfil da moto">${Array.from({ length: 10 }, () => "<i></i>").join("")}</div>
          <div class="dash-inst grande" id="i-vel"></div>
          <div class="dash-velo-rodape"><div class="dash-marcha"><small>MARCHA</small><b id="dash-marcha">—</b></div><div class="dash-rpm"><small>ROTAÇÃO</small><b id="dash-rpm">—</b></div></div>
        </section>
        <section class="dash-col">
          <div class="dash-quadro dash-cons">
            <div class="dash-inst" id="i-cons"></div>
            <div class="dash-nota" id="dash-falta"></div>
            <div class="dash-cons-curva">
              <div class="dash-cons-curva-top"><span>CONSUMO ESTIMADO · 60 s</span><span>L/100 km</span></div>
              <canvas id="dash-consumo-curva" role="img" aria-label="Curva do consumo estimado nos últimos 60 segundos"></canvas>
              <small id="dash-cons-origem">Estimativa depende da vazão e do tempo morto do perfil.</small>
            </div>
          </div>
          <div class="dash-quadro dash-freio">
            <div class="dash-rot">FREIO <span class="fraco">pastilha</span></div>
            <div class="dash-freio-lin"><div class="dash-temp"><b id="dash-temp">—</b><span>°C</span></div><div class="dash-estado" id="dash-estado">—</div></div>
            <div class="dash-carga"><div class="dash-carga-cab"><small>CARGA</small><b id="dash-carga-v">— %</b></div><div class="dash-carga-barra"><span id="dash-carga-b"></span></div></div>
          </div>
        </section>
      </div>`;
  }

  function instrumentos() {
    const M = (id, op) => { const d = el.querySelector("#" + id); if (d) inst[id] = new LAV.Mostrador(d, op); };
    const g = (v) => `${(v / G).toFixed(2).replace(".", ",")} g`;
    if (vista === "pilotagem") {
      const t = Number(moto("pot_rpm")) || null;
      M("i-vel", { min: 0, max: 180, maior: 20, menores: 4, unidade: "km/h", titulo: "VELOCIDADE", casas: 0 });
      M("i-cons", { min: 0, max: 15, maior: 3, menores: 3, unidade: "L/100 km", titulo: "CONSUMO", casas: 1, interno: (v) => "",
        faixas: [{ de: 0, ate: 5, estado: "ok" }, { de: 5, ate: 10, estado: "aviso" }, { de: 10, ate: 15, estado: "erro" }] });
      inst.refRpm = t;
      nav = criarNav(el.querySelector("#dash-nav"));
    } else if (vista === "dinamica") {
      for (const [k, t] of [["ax", "ACEL. X"], ["ay", "ACEL. Y"], ["az", "ACEL. Z"]])
        M("i-" + k, { min: -20, max: 20, maior: 10, menores: 5, unidade: "m/s²", titulo: t, casas: 2, interno: g });
      M("i-roll", { min: -60, max: 60, maior: 20, menores: 4, unidade: "°", titulo: "INCLINAÇÃO", casas: 1 });
    } else {
      M("i-rpm", { min: 0, max: 11000, maior: 1000, menores: 2, fator: 1000, unidade: "rpm", titulo: "ROTAÇÃO", casas: 0 });
      M("i-map", { min: 0, max: 110, maior: 10, menores: 2, unidade: "kPa", titulo: "MAP", casas: 1 });
      M("i-bico", { min: 0, max: 20, maior: 2, menores: 2, unidade: "ms", titulo: "BICO", casas: 3 });
    }
  }

  function limparVista() {
    Object.values(inst).forEach((m) => m?.destruir?.());
    inst = {};
    if (nav) { nav.ro.disconnect(); nav.map.remove(); nav = null; }
  }

  function trocarVista(v) {
    vista = VISTAS.some(([k]) => k === v) ? v : "pilotagem";
    LAV.prefs.salvar("dash.vista", vista);
    limparVista();
    el.querySelectorAll("[data-vista]").forEach((b) => b.classList.toggle("ativo", b.dataset.vista === vista));
    const box = el.querySelector("#dash-corpo");
    box.innerHTML = corpo();
    instrumentos();
    if (vista === "pilotagem") { el.querySelector("#dash-log").onclick = () => (log ? pararLog() : iniciarLog()); estadoLog(); }
    versao = -1;
  }

  function montar(alvo) {
    el = alvo;
    acum = { comb_g: 0, dist_km: 0, t: null };
    curvaConsumo = [];
    el.innerHTML = `<div class="dash-topo">
        <div class="vistas" role="tablist">${VISTAS.map(([k, t]) => `<button data-vista="${k}" role="tab">${t}</button>`).join("")}</div>
        ${controlesReplay()}
      </div>
      <div id="dash-corpo"></div>`;
    el.querySelectorAll("[data-vista]").forEach((b) => (b.onclick = () => trocarVista(b.dataset.vista)));
    ligarReplay();
    trocarVista(vista);
    estadoReplay();
  }

  function ligarReplay() {
    const q = (s) => el.querySelector(s);
    q("#rp-play").onclick = () => { const e = LAV.replay.estado(); if (e.ativo) LAV.replay.continuar(); else iniciarReplay(sessaoSel()); };
    q("#rp-pausa").onclick = () => LAV.replay.pausar();
    q("#rp-parar").onclick = () => { LAV.replay.parar(); LAV.falhas.limpar(); LAV.dados.limpar(); };
    q("#rp-vel").onchange = (e) => LAV.replay.velocidade(+e.target.value);
    q("#rp-laco").onchange = (e) => LAV.replay.laco(e.target.checked);
    q("#vt-dividir").onclick = mostrarVoltas;
    q("#vt-res").onclick = (e) => {
      const n = +e.target.closest("[data-volta]")?.dataset.volta;
      const v = n && voltasRes?.voltas.find((x) => x.n === n);
      if (v) iniciarReplay(LAV.voltas.recortar(sessaoSel(), v));
    };
  }

  // ---------------- replay (motor: chat 2.1) ----------------
  function estadoReplay() {
    const e = LAV.replay.estado(), c = LAV.falhas.contagem();
    const falhas = Object.entries(c).map(([k, n]) => `${LAV.falhas.TIPOS[k]}: ${n}`).join(", ");
    const alvo = el.querySelector("#rp-estado");
    if (alvo) alvo.innerHTML = e.ativo ? `<span class="selo-sim">SIMULADO</span> ${e.fim ? "fim" : e.pausado ? "pausado" : "tocando"} ${fmtT(e.t)} / ${fmtT(e.duracao)} · ${e.velocidade}×${falhas ? ` · ${LAV.esc(falhas)}` : ""}` : "";
  }
  function iniciarReplay(sessao) {
    if (!sessao) return;
    const f = el.querySelector("#rp-falha").value;
    if (f) LAV.falhas.cenario(f); else LAV.falhas.limpar();
    LAV.dados.limpar();
    acum = { comb_g: 0, dist_km: 0, t: null };
    curvaConsumo = [];
    LAV.replay.iniciar(sessao, { velocidade: +el.querySelector("#rp-vel").value, laco: el.querySelector("#rp-laco").checked });
  }
  function mostrarVoltas() {
    const s = sessaoSel(), box = el.querySelector("#vt-res");
    if (!s) { box.textContent = "sem sessão"; return; }
    voltasRes = LAV.voltas.dividir(s);
    if (!voltasRes.voltas.length) { box.textContent = voltasRes.motivo; return; }
    box.innerHTML = voltasRes.voltas.map((v) => `<button data-volta="${v.n}">${v.n === voltasRes.melhor ? "★ " : ""}V${v.n} ${fmtT(v.duracao_s)}</button>`).join(" ");
  }

  // ---------------- log bruto (achado 12) ----------------
  // A cada 250 ms copia de cada canal as amostras NOVAS (horario > ultima copiada), no horario delas.
  // Uma linha por horario de amostra; canal sem amostra naquele horario fica vazio. Reabre em Ensaios.
  function iniciarLog() {
    log = { t0: Date.now(), t0App: LAV.vivo.agoraS(), ult: {}, linhas: new Map(), ids: new Set(), simulado: false };
    acum = { comb_g: 0, dist_km: 0, t: null };
    const copiar = () => {
      for (const v of LAV.VARIAVEIS) {
        const s = LAV.vivo.serie(v.id, 5000);
        if (!s.ys.length) continue;
        const desde = log.ult[v.id] ?? log.t0App;
        for (let k = 0; k < s.xs.length; k++) {
          const x = s.xs[k];
          if (!(x > desde) || !Number.isFinite(s.ys[k])) continue;
          const chave = Math.round(x * 1000); // ms do relogio do app
          let linha = log.linhas.get(chave); if (!linha) { linha = {}; log.linhas.set(chave, linha); }
          linha[v.id] = s.ys[k]; log.ids.add(v.id);
        }
        log.ult[v.id] = s.xs[s.xs.length - 1];
        if (LAV.vivo.ultimo(v.id)?.simulado) log.simulado = true;
      }
    };
    log.copiar = copiar;
    log.timer = setInterval(copiar, 250);
    estadoLog();
  }
  function pararLog() {
    clearInterval(log.timer); log.copiar();
    const ids = [...log.ids], hh = (n, d = 2) => String(n).padStart(d, "0");
    const cab = ["Horario", ...ids.map((id) => LAV.variavel[id].csv[0])];
    const corpo = [...log.linhas.keys()].sort((a, b) => a - b).map((ms) => {
      const d = new Date(log.t0 + (ms - log.t0App * 1000)), l = log.linhas.get(ms);
      return [`${hh(d.getHours())}:${hh(d.getMinutes())}:${hh(d.getSeconds())}.${hh(d.getMilliseconds(), 3)}`, ...ids.map((id) => (id in l ? l[id] : ""))].join(",");
    });
    const d = new Date(log.t0), nome = `log_${d.toISOString().slice(0, 10)}_${hh(d.getHours())}${hh(d.getMinutes())}${log.simulado ? "_SIMULADO" : ""}.csv`;
    if (corpo.length) LAV.baixar(nome, [cab.join(","), ...corpo].join("\n"), "text/csv");
    else alert("Nenhuma amostra chegou durante o log: nada foi salvo.");
    log = null; estadoLog();
  }
  function estadoLog() {
    const b = el?.querySelector("#dash-log"); if (!b) return;
    b.classList.toggle("gravando", !!log);
    el.querySelector("#dash-log-txt").textContent = log ? `PARAR LOG · ${fmtT((Date.now() - log.t0) / 1000)} · ${log.linhas.size} linhas` : "INICIAR LOG";
  }

  // ---------------- atualizacao ----------------
  function integrarConsumo(c) {
    const agora = performance.now() / 1000;
    if (!c.falta) {
      if (acum.t !== null) { const dt = Math.min(1, agora - acum.t) * escalaTempo(); acum.comb_g += c.gs * dt; if (c.vel) acum.dist_km += (c.vel * dt) / 3600; }
      acum.t = agora;
    } else acum.t = null;
    return acum.dist_km > 0.05 ? (acum.comb_g / 1000 / DENS_GASOLINA / acum.dist_km) * 100 : null;
  }

  function registrarCurvaConsumo(c) {
    if (c.falta || !Number.isFinite(c.t)) return;
    const ultimo = curvaConsumo[curvaConsumo.length - 1];
    if (ultimo && c.t <= ultimo.t) return;
    curvaConsumo.push({ t: c.t, l100: Number.isFinite(c.l100) ? c.l100 : null });
    const corte = c.t - JANELA_CURVA_CONSUMO_S;
    while (curvaConsumo.length && curvaConsumo[0].t < corte) curvaConsumo.shift();
    if (curvaConsumo.length > 600) curvaConsumo.splice(0, curvaConsumo.length - 600);
  }

  function desenharCurvaConsumo() {
    const cv = el?.querySelector("#dash-consumo-curva");
    if (!cv) return;
    const W = cv.clientWidth, H = cv.clientHeight, dpr = devicePixelRatio || 1;
    if (!W || !H) return;
    if (cv.width !== Math.round(W * dpr) || cv.height !== Math.round(H * dpr)) {
      cv.width = Math.round(W * dpr); cv.height = Math.round(H * dpr);
    }
    const g = cv.getContext("2d");
    g.setTransform(dpr, 0, 0, dpr, 0, 0); g.clearRect(0, 0, W, H);
    const m = { e: 30, d: 5, t: 5, b: 17 }, pw = W - m.e - m.d, ph = H - m.t - m.b;
    if (pw <= 8 || ph <= 8) return;
    const tMax = LAV.vivo.agoraS(), tMin = tMax - JANELA_CURVA_CONSUMO_S, maxY = 15;
    g.font = "9px system-ui, sans-serif"; g.lineWidth = 1;
    g.strokeStyle = LAV.tema.c("grade"); g.fillStyle = LAV.tema.c("mudo");
    for (const v of [0, 5, 10, 15]) {
      const y = m.t + ph * (1 - v / maxY);
      g.beginPath(); g.moveTo(m.e, y); g.lineTo(W - m.d, y); g.stroke();
      g.textAlign = "right"; g.textBaseline = "middle"; g.fillText(String(v), m.e - 4, y);
    }
    for (const [x, label] of [[m.e, "60 s"], [m.e + pw / 2, "30 s"], [m.e + pw, "agora"]]) {
      g.beginPath(); g.moveTo(x, m.t); g.lineTo(x, m.t + ph); g.stroke();
      g.textAlign = x === m.e ? "left" : x === m.e + pw ? "right" : "center";
      g.textBaseline = "top"; g.fillText(label, x, m.t + ph + 3);
    }
    const pontos = curvaConsumo.filter((p) => p.t >= tMin && p.t <= tMax);
    if (!pontos.some((p) => Number.isFinite(p.l100))) {
      g.fillStyle = LAV.tema.c("mudo"); g.textAlign = "center"; g.textBaseline = "middle";
      g.fillText("aguardando bico, tensão e velocidade", m.e + pw / 2, m.t + ph / 2);
      return;
    }
    g.strokeStyle = LAV.tema.serie(0); g.fillStyle = LAV.tema.serie(0); g.lineWidth = 2;
    g.beginPath(); let aberto = false;
    for (const p of pontos) {
      if (!Number.isFinite(p.l100)) { aberto = false; continue; }
      const x = m.e + ((p.t - tMin) / JANELA_CURVA_CONSUMO_S) * pw;
      const y = m.t + ph * (1 - Math.min(maxY, Math.max(0, p.l100)) / maxY);
      if (aberto) g.lineTo(x, y); else { g.moveTo(x, y); aberto = true; }
      g.fillRect(x - 1.5, y - 1.5, 3, 3);
    }
    g.stroke();
  }

  function pilotagem() {
    const q = (s) => el.querySelector(s);
    const vel = PRIMEIRO(C.vel);
    inst["i-vel"]?.definir(vel ? vel.v : null);
    const rpm = PRIMEIRO(C.rpm), ref = inst.refRpm, ESC = 1.2;
    const n = rpm && ref ? Math.round(Math.min(1, rpm.v / (ref * ESC)) * 10) : 0, kRef = 10 / ESC;
    q("#dash-luzes").querySelectorAll("i").forEach((s, k) => { s.className = k < n ? (k + 1 > kRef ? "alto" : k + 1 > kRef - 2 ? "medio" : "aceso") : ""; });
    const m = PRIMEIRO(C.marcha), mm = q("#dash-marcha");
    if (mm) mm.innerHTML = m ? (m.v === 0 ? "N" : `${Math.round(m.v)}<sup>a</sup>`) : "—";
    const rr = q("#dash-rpm"); if (rr) rr.innerHTML = rpm ? `${num(rpm.v, 0)}<span>rpm</span>` : "—";
    // consumo
    const c = consumo(), media = integrarConsumo(c);
    registrarCurvaConsumo(c); desenharCurvaConsumo();
    inst["i-cons"]?.definir(c.falta || c.l100 === null ? null : c.l100);
    const ti = inst["i-cons"]?.txtInt; if (ti) ti.textContent = media === null ? "média —" : `média ${num(media, 1)}`;
    q("#dash-falta").innerHTML = c.falta ? LAV.esc(c.falta) : c.l100 === null ? `parado: ${num(c.lh, 2)} L/h` : c.sim ? '<span class="selo-sim">SIMULADO</span>' : "";
    const origem = q("#dash-cons-origem");
    if (origem) origem.textContent = c.falta ? "Estimativa indisponível até chegar dado válido." : c.sim ? "SIMULADO · curva genérica de tempo morto." : c.generica ? "ESTIMATIVA · usa vazão estimada e tempo morto genérico." : "ESTIMATIVA · parâmetros do perfil ativo.";
    // freio
    const tf = PRIMEIRO(C.freio);
    q("#dash-temp").textContent = tf ? num(tf.v, 0) : "—";
    const est = q("#dash-estado"), s = LAV.vivo.serie("termopar1", 10000);
    if (tf && s.ys.length > 5) {
      const dTdt = (s.ys[s.ys.length - 1] - s.ys[0]) / Math.max(1, s.xs[s.xs.length - 1] - s.xs[0]);
      const [txt, cls] = Math.abs(dTdt) < 0.5 ? ["ESTÁVEL", "ok"] : dTdt > 0 ? ["AQUECENDO", "aviso"] : ["ESFRIANDO", "frio"];
      est.innerHTML = `<span class="dash-led"></span>${txt}`; est.className = "dash-estado " + cls;
    } else { est.textContent = "—"; est.className = "dash-estado"; }
    const cg = PRIMEIRO(C.carga);
    q("#dash-carga-v").textContent = cg ? `${num(cg.v, 0)} %` : "— %";
    q("#dash-carga-b").style.transform = `scaleX(${cg ? Math.min(100, Math.max(0, cg.v)) / 100 : 0})`;
    const la = atual("lat"), lo = atual("long");
    if (la && lo && Math.abs(la.v) <= 90 && Math.abs(lo.v) <= 180 && !(la.v === 0 && lo.v === 0)) posNav(la.v, lo.v);
  }

  function dinamica() {
    for (const k of ["x", "y", "z"]) inst["i-a" + k]?.definir(atual("acel_" + k)?.v ?? null);
    inst["i-roll"]?.definir(atual("roll")?.v ?? null);
    const cv = el.querySelector("#disp"); if (!cv) return;
    const sx = LAV.vivo.serie("acel_x", 5000), sy = LAV.vivo.serie("acel_y", 5000);
    const nPts = Math.min(sx.ys.length, sy.ys.length), dpr = devicePixelRatio || 1, W = cv.clientWidth, H = cv.clientHeight;
    if (!W || !H) return;
    if (cv.width !== Math.round(W * dpr)) { cv.width = Math.round(W * dpr); cv.height = Math.round(H * dpr); }
    const g = cv.getContext("2d"); g.setTransform(dpr, 0, 0, dpr, 0, 0); g.clearRect(0, 0, W, H);
    const lim = 20, cx = W / 2, cy = H / 2, esc = (Math.min(W, H) / 2 - 14) / lim;
    g.strokeStyle = LAV.tema.c("grade"); g.lineWidth = 1;
    for (const r of [G, 2 * G]) { g.beginPath(); g.arc(cx, cy, r * esc, 0, 7); g.stroke(); }
    g.beginPath(); g.moveTo(cx - lim * esc, cy); g.lineTo(cx + lim * esc, cy); g.moveTo(cx, cy - lim * esc); g.lineTo(cx, cy + lim * esc); g.stroke();
    g.fillStyle = LAV.tema.c("mudo"); g.font = "10px system-ui, sans-serif";
    g.fillText("1 g", cx + G * esc + 3, cy - 3); g.fillText("2 g", cx + 2 * G * esc + 3, cy - 3); g.fillText("X →", W - 26, cy - 4); g.fillText("Y ↑", cx + 4, 12);
    // pares na mesma posicao (X e Y vem da mesma IMU, no mesmo horario); cada amostra = um ponto
    g.fillStyle = LAV.tema.serie(0);
    const ox = sx.ys.length - nPts, oy = sy.ys.length - nPts;
    for (let k = 0; k < nPts; k++) { const x = sx.ys[ox + k], y = sy.ys[oy + k]; if (Number.isFinite(x) && Number.isFinite(y)) g.fillRect(cx + x * esc - 1.5, cy - y * esc - 1.5, 3, 3); }
    el.querySelector("#disp-n").textContent = nPts ? `${nPts} amostras` : "sem dado da IMU";
  }

  function motor() {
    inst["i-rpm"]?.definir(PRIMEIRO(C.rpm)?.v ?? null);
    const map = atual("map_kpa"), bico = PRIMEIRO(C.ti);
    inst["i-map"]?.definir(map?.v ?? null);
    inst["i-bico"]?.definir(bico?.v ?? null);
    const mapFonte = el.querySelector("#dash-map-fonte"), bicoFonte = el.querySelector("#dash-bico-fonte");
    if (mapFonte) mapFonte.textContent = map ? (map.fonte === "esp32/analog" ? "MAP · ESP32 ANALÓGICO" : `MAP · ${map.fonte}`) : "MAP · SEM SINAL";
    if (bicoFonte) bicoFonte.textContent = !bico ? "BICO · SEM SINAL" : bico.id === "bico_largura_ms" ? "BICO · ESP32 ANALÓGICO" : "BICO · COMANDO ECU";
    el.querySelectorAll("[data-l]").forEach((d) => {
      const u = atual(d.dataset.l), v = LAV.variavel[d.dataset.l];
      const txt = u ? num(u.v, v?.casas ?? 1) : "—", b = d.querySelector("b");
      if (b.textContent !== txt) b.textContent = txt;
      d.classList.toggle("sem-dado", !u);
    });
  }

  function quadro() {
    if (!el) return;
    const t = performance.now();
    if (t - tQ < 100) return;
    tQ = t; estadoReplay(); estadoLog();
    const v = LAV.vivo.versao();
    if (v === versao && t - (quadro.tVelho || 0) < 1000) return; // sem dado novo: so reavalia "velho" 1x/s
    versao = v; quadro.tVelho = t;
    if (vista === "pilotagem") pilotagem(); else if (vista === "dinamica") dinamica(); else motor();
  }

  return { titulo: "Dashboard", icone: "painel", ordem: 3.5, montar, quadro,
    desmontar() { limparVista(); el = null; } }; // o log continua gravando ao trocar de tela
})();
