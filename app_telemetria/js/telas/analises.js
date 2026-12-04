// =====================================================================================
// ANALISES: sobrepor canais, ensaios e o ao vivo. Eixo X = tempo, distancia ou um canal.
// Eixos Y por unidade (ou um painel por unidade, ou normalizado). Zoom/arrasto em X
// sincronizado entre paineis; cursor compartilhado com o mapa. Filtro (media movel) e
// "ocultar fora da faixa" geram COPIAS para desenho: os dados brutos nao mudam.
// =====================================================================================
"use strict";

LAV.telas.analises = (() => {
  const PALETA = ["#ffeb3b", "#69f0ae", "#2196f3", "#ff8a65", "#ce93d8", "#4dd0e1", "#f06292", "#aed581"];
  const PADRAO = { sessoes: [], aoVivo: false, x: "tempo", xCanal: "veloc", canais: ["acel_x", "acel_y"], layout: "unidade", filtro: 1, bruto: false, ocultarFora: false };
  // leitura bruta: filtro e "ocultar fora da faixa" nunca voltam ligados de uma sessao anterior
  let cfg = { ...PADRAO, ...LAV.prefs.ler("analise.cfg", {}), filtro: 1, ocultarFora: false };
  let el, plots = [], chavesPaineis = "", mapa = null, sessoesMapa = [], vivo = null, versaoVivo = -1, tVivo = 0, tStats = 0, canaisVivo = "";

  const salvarCfg = () => LAV.prefs.salvar("analise.cfg", { ...cfg, sessoes: [], filtro: 1, ocultarFora: false });
  const fontes = () => {
    const ss = LAV.sessoes.lista.filter((s) => cfg.sessoes.includes(s.id));
    if (cfg.aoVivo && vivo) ss.push(vivo);
    return ss;
  };
  // eixo X de um canal: no ao vivo, canais do ESP32 tem horario proprio (s.tCanal[id]);
  // distancia e dispersao so valem para canais no mesmo horario da base
  const xDe = (s, id) => {
    if (id && s.tCanal?.[id]) return cfg.x === "tempo" ? s.tCanal[id] : null;
    if (cfg.x === "canal" && s.tCanal?.[cfg.xCanal]) return null;
    return cfg.x === "tempo" ? s.t : cfg.x === "distancia" ? s.dist : s.canais[cfg.xCanal];
  };

  // ---------------- layout da tela ----------------
  function montar(alvo) {
    el = alvo;
    plots.forEach((p) => p.destruir()); plots = []; chavesPaineis = ""; // tela remontada: canvases novos
    // abre por padrao o primeiro ensaio carregado
    if (!cfg.sessoes.length && LAV.sessoes.lista.length) cfg.sessoes = [LAV.sessoes.lista[0].id];
    cfg.sessoes = cfg.sessoes.filter((id) => LAV.sessoes.obter(id));
    if (cfg.aoVivo) { vivo = LAV.sessoes.doVivo(); canaisVivo = Object.keys(vivo.canais).sort().join(","); } // ja abre com os canais que estao chegando
    el.innerHTML = `<div class="analise">
      <div class="lado" id="lado"></div>
      <div class="graficos">
        <div class="linha pequeno fraco" id="barra"></div>
        <div class="area-dados">
          <div id="paineis" style="display:flex;flex-direction:column;gap:8px;flex:1 1 auto;min-height:0"></div>
          <div class="painel painel-mapa"><div class="pequeno fraco">Percurso (GPS) — passe o dedo/mouse para mover o cursor</div><canvas id="mapa"></canvas></div>
        </div>
        <div class="painel stats"><div class="pequeno fraco">Estatísticas no trecho visível</div><div id="stats"></div></div>
      </div></div>`;
    mapa = new LAV.Mapa(el.querySelector("#mapa"), { aoApontar: (k, i) => {
      const s = sessoesMapa[k], xs = s && xDe(s);
      if (xs && cfg.x !== "canal") plots[0]?.definirCursor(xs[i]);
    } });
    lado();
    atualizar(true);
  }

  function lado() {
    const L = el.querySelector("#lado");
    const ss = LAV.sessoes.lista;
    const presentes = new Set(fontes().flatMap((s) => Object.keys(s.canais)));
    const agrupados = new Set(LAV.GRUPOS.flatMap((g) => g.variaveis));
    const grupos = [...LAV.GRUPOS, { titulo: "OUTROS", variaveis: LAV.VARIAVEIS.map((v) => v.id).filter((id) => !agrupados.has(id)) }];
    const salvas = LAV.armazem.lista("analise");
    L.innerHTML = `
      <div class="cartao"><b>Fontes</b>
        ${ss.map((s) => `<label><input type="checkbox" data-ses="${s.id}" ${cfg.sessoes.includes(s.id) ? "checked" : ""}>
          <span class="ponto-estado" style="background:${LAV.tema.serie(s.cor)}"></span> ${LAV.esc(s.nome)} ${s.origem === "simulado" ? '<span class="selo-sim">SIM</span>' : ""}</label>`).join("")}
        <label><input type="checkbox" id="aovivo" ${cfg.aoVivo ? "checked" : ""}> Ao vivo ${LAV.conexao.DEMO ? '<span class="selo-sim">SIMULADO</span>' : ""}</label>
        ${ss.length ? "" : `<div class="pequeno" style="margin-top:6px;color:var(--aviso)">${presentes.size ? "" : "Nenhuma fonte com dados agora (nenhum ensaio aberto e nada chegando ao vivo). "}Abra um ensaio:</div>
          <div class="linha" id="abrir-rapido" style="margin-top:4px"><button id="abrir-csv">Abrir CSV…</button><input id="arq-csv" type="file" accept=".csv,.txt,text/csv,text/plain" multiple hidden></div>
          <div class="pequeno" id="abrir-msg"></div>`}
      </div>
      <div class="cartao"><b>Eixo X</b>
        <label><input type="radio" name="x" value="tempo" ${cfg.x === "tempo" ? "checked" : ""}> Tempo desde o início</label>
        <label><input type="radio" name="x" value="distancia" ${cfg.x === "distancia" ? "checked" : ""}> Distância</label>
        <label><input type="radio" name="x" value="canal" ${cfg.x === "canal" ? "checked" : ""}> Canal (dispersão):</label>
        <select id="xcanal" style="width:100%">${LAV.VARIAVEIS.map((v) => `<option value="${v.id}" ${v.id === cfg.xCanal ? "selected" : ""}>${v.rotulo}</option>`).join("")}</select>
      </div>
      <div class="cartao"><b>Eixos Y</b>
        <label><input type="radio" name="lay" value="paineis" ${cfg.layout !== "normalizado" ? "checked" : ""}> Um painel por unidade (mesmo eixo X)</label>
        <label><input type="radio" name="lay" value="normalizado" ${cfg.layout === "normalizado" ? "checked" : ""}> Normalizado (0–1)</label>
      </div>
      <div class="cartao"><b>Filtro</b> <span class="fraco pequeno">(só no desenho)</span>
        <label>Média móvel: <b id="fv">${cfg.filtro}</b> amostras<input id="filtro" type="range" min="1" max="50" value="${cfg.filtro}" style="width:100%"></label>
        <label><input type="checkbox" id="bruto" ${cfg.bruto ? "checked" : ""}> Mostrar bruto junto</label>
        <label><input type="checkbox" id="fora" ${cfg.ocultarFora ? "checked" : ""}> Ocultar valores fora da faixa</label>
      </div>
      <div class="cartao canais"><b>Canais</b>
        ${grupos.map((g) => `<div class="grupo">${g.titulo}</div>` + g.variaveis.map((id) => {
          const v = LAV.variavel[id], tem = presentes.has(id), e = LAV.ESTADOS[v.estado];
          // canal sem dado nas fontes atuais continua SELECIONAVEL (aparece quando o dado chegar)
          return `<label class="${tem ? "" : "desl"}" title="${LAV.esc(`${v.rotulo} — ${e?.rotulo || ""} · ${v.tipo || ""} · ${typeof v.taxa === "number" ? v.taxa + " Hz" : v.taxa || ""}${tem ? "" : " · sem dado nas fontes escolhidas agora (pode marcar: aparece quando chegar)"}`)}">
            <input type="checkbox" data-canal="${id}" ${cfg.canais.includes(id) ? "checked" : ""}>
            <span class="ponto-estado" style="background:${e?.cor}"></span>${v.rotulo} <span class="fraco pequeno">${v.unidade}</span></label>`;
        }).join("")).join("")}
      </div>
      <div class="cartao"><b>Salvar e exportar</b>
        <div class="linha" style="margin-top:6px"><button id="salvar">Salvar análise</button>
        ${salvas.length ? `<select id="abrir"><option value="">Abrir…</option>${salvas.map((a) => `<option value="${a.id}">${LAV.esc(a.nome)}</option>`).join("")}</select>` : ""}</div>
        <div class="linha" style="margin-top:6px"><button id="png">PNG</button><button id="csv">CSV do trecho</button><button id="json">Config JSON</button></div>
      </div>`;
    const on = (q, ev, f) => L.querySelectorAll(q).forEach((x) => x.addEventListener(ev, f));
    const mudou = (reLado = false) => { salvarCfg(); if (reLado) lado(); atualizar(true); };
    on("[data-ses]", "change", (e) => { const id = e.target.dataset.ses; cfg.sessoes = e.target.checked ? [...cfg.sessoes, id] : cfg.sessoes.filter((x) => x !== id); mudou(true); });
    on("#aovivo", "change", (e) => { cfg.aoVivo = e.target.checked; vivo = cfg.aoVivo ? LAV.sessoes.doVivo() : null; canaisVivo = ""; mudou(true); });
    on("input[name=x]", "change", (e) => { cfg.x = e.target.value; mudou(); });
    on("#xcanal", "change", (e) => { cfg.xCanal = e.target.value; if (cfg.x === "canal") mudou(); else salvarCfg(); });
    on("input[name=lay]", "change", (e) => { cfg.layout = e.target.value; mudou(); });
    on("#filtro", "input", (e) => { cfg.filtro = +e.target.value; L.querySelector("#fv").textContent = cfg.filtro; mudou(); });
    on("#bruto", "change", (e) => { cfg.bruto = e.target.checked; mudou(); });
    on("#fora", "change", (e) => { cfg.ocultarFora = e.target.checked; mudou(); });
    on("[data-canal]", "change", (e) => { const id = e.target.dataset.canal; cfg.canais = e.target.checked ? [...cfg.canais, id] : cfg.canais.filter((x) => x !== id); mudou(); });
    on("#salvar", "click", () => {
      const nome = prompt("Nome desta análise:"); if (!nome) return;
      LAV.armazem.salvar("analise", { nome, cfg: { ...cfg, sessoes: [], sessoesNomes: fontes().map((s) => s.nome) } }); lado();
    });
    on("#abrir", "change", (e) => {
      const a = LAV.armazem.obter("analise", e.target.value); if (!a) return;
      cfg = { ...PADRAO, ...a.cfg, sessoes: LAV.sessoes.lista.filter((s) => a.cfg.sessoesNomes?.includes(s.nome)).map((s) => s.id) };
      mudou(true);
    });
    on("#abrir-csv", "click", () => L.querySelector("#arq-csv").click());
    on("#arq-csv", "change", async (e) => {
      const m = L.querySelector("#abrir-msg");
      for (const f of e.target.files) {
        try { m.textContent = `lendo ${f.name}…`; const s = LAV.sessoes.deArquivo(f.name, await f.text()); cfg.sessoes.push(s.id); }
        catch (err) { m.textContent = `${f.name}: ${err.message}`; return; }
      }
      salvarCfg(); lado(); atualizar(true);
    });
    if (L.querySelector("#abrir-rapido")) {
      fetch("exemplos/indice.json", { cache: "no-cache" }).then((r) => (r.ok ? r.json() : { exemplos: [] })).then(({ exemplos = [] }) => {
        const box = L.querySelector("#abrir-rapido");
        for (const ex of exemplos) {
          if (!box) break;
          const b = LAV.h(`<button>Exemplo: ${LAV.esc(ex.nome.replace(/\.csv$/i, ""))}</button>`);
          b.onclick = async () => {
            const m = L.querySelector("#abrir-msg");
            try {
              m.textContent = "baixando…";
              const r = await fetch(ex.url);
              if (!r.ok) throw new Error(`HTTP ${r.status}`);
              const s = LAV.sessoes.deArquivo(ex.nome, await r.text());
              cfg.sessoes.push(s.id); salvarCfg(); lado(); atualizar(true);
            } catch (err) { m.textContent = `${ex.nome}: ${err.message}`; }
          };
          box.appendChild(b);
        }
      }).catch(() => {});
    }
    on("#png", "click", exportarPNG);
    on("#csv", "click", exportarCSV);
    on("#json", "click", () => LAV.baixar("analise_lav.json", JSON.stringify({ ...cfg, sessoes: [], sessoesNomes: fontes().map((s) => s.nome) }, null, 2)));
  }

  // ---------------- series ----------------
  function series() {
    const ss = fontes(), avisos = [], out = [];
    let k = 0;
    for (const id of cfg.canais) {
      const v = LAV.variavel[id];
      ss.forEach((s) => {
        const ysBruto = s.canais[id], xs = xDe(s, id);
        if (!ysBruto) return;
        if (!xs) { avisos.push(s.tCanal?.[id] ? `${v.rotulo}: chega em outro horário (ESP32), só aparece com eixo X = tempo` : `${s.nome}: sem ${cfg.x === "distancia" ? "distância (falta GPS/velocidade)" : "o canal do eixo X"}`); return; }
        let ys = ysBruto;
        if (cfg.ocultarFora) { ys = Float64Array.from(ys, (y) => (LAV.naFaixa(id, y) ? y : NaN)); }
        const filtrado = LAV.csv.mediaMovel(ys, cfg.filtro);
        const cor = ss.length > 1 && cfg.canais.length === 1 ? s.cor : PALETA[k % PALETA.length];
        const nome = ss.length > 1 ? `${v.rotulo} · ${s.nome}` : v.rotulo;
        const base = { xs, eixo: v.unidade || id, unidade: v.unidade, casas: v.casas ?? 2, sessao: s, canal: id, quebra: cfg.x === "tempo" ? (s.quebra?.[id] ?? s.quebraBase) : undefined };
        if (cfg.bruto && cfg.filtro > 1) out.push({ ...base, nome: nome + " (bruto)", cor, ys, fraca: true });
        out.push({ ...base, nome: nome + (cfg.filtro > 1 ? ` (MM${cfg.filtro})` : ""), cor, ys: filtrado });
        k++;
      });
    }
    if (cfg.layout === "normalizado") for (const s of out) {
      let a = Infinity, b = -Infinity;
      for (const y of s.ys) if (!Number.isNaN(y)) { if (y < a) a = y; if (y > b) b = y; }
      const d = b - a || 1;
      s.yOriginal = s.ys; s.ys = Float64Array.from(s.ys, (y) => (y - a) / d);
      s.normalizado = true; s.unidadeReal = s.unidade; s.eixo = "norm"; s.unidade = "";
    }
    return { out, avisos, ss };
  }

  function atualizar(reconstruir) {
    const { out, avisos, ss } = series();
    const grupos = new Map();
    for (const s of out) {
      const chave = cfg.layout === "normalizado" ? "norm" : s.eixo; // um eixo Y por painel: unidades diferentes nunca dividem o quadro
      if (!grupos.has(chave)) grupos.set(chave, []);
      grupos.get(chave).push(s);
    }
    if (!grupos.size) grupos.set("unico", []);
    const chaves = [...grupos.keys()].join("|") + cfg.x;
    const eixoX = cfg.x === "canal" ? { tipo: "canal", unidade: LAV.variavel[cfg.xCanal].unidade } : { tipo: cfg.x };
    const dispersao = cfg.x === "canal";
    if (chaves !== chavesPaineis) {
      const vista = plots[0]?.vista || null;
      plots.forEach((p) => p.destruir());
      const box = el.querySelector("#paineis");
      box.innerHTML = "";
      plots = [...grupos.keys()].map((_, i, arr) => {
        const div = LAV.h(`<div class="painel"><canvas></canvas></div>`);
        box.appendChild(div);
        return new LAV.Plot(div.querySelector("canvas"), { grupo: "analise", eixoX: i === arr.length - 1, aoCursor: cursorNoMapa });
      });
      chavesPaineis = chaves;
      if (vista && !dispersao) plots.forEach((p) => (p.vista = vista));
    }
    [...grupos.values()].forEach((sr, i) => plots[i].definir({ series: sr, eixoX, dispersao }, !reconstruir || true));
    if (!out.length) plots[0].textoVazio = !cfg.canais.length ? "escolha canais na lista ao lado"
      : !ss.some((x) => Object.keys(x.canais).length) ? "nenhuma fonte com dados: abra um ensaio (botões em Fontes) ou ligue a aquisição"
      : "os canais marcados não têm dado nas fontes escolhidas";
    if (reconstruir) {
      // mapa: ensaios das fontes com GPS
      sessoesMapa = ss.filter((s) => s.canais.lat && s.canais.long);
      mapa.definir({ trilhas: sessoesMapa.map((s) => ({ nome: s.nome, cor: s.cor || "#fff", lat: s.canais.lat, lon: s.canais.long })), tracado: LAV.armazem.ativo("tracado") }, true);
      const vivoTxt = cfg.aoVivo ? (LAV.conexao.DEMO ? ' · <span class="selo-sim">AO VIVO SIMULADO</span>' : " · ao vivo") : "";
      el.querySelector("#barra").innerHTML = `Roda = zoom · arrastar = mover · Shift+arrastar = selecionar trecho · duplo clique = tudo${vivoTxt}
        ${avisos.length ? `<span style="color:var(--aviso)">· ${LAV.esc([...new Set(avisos)].join("; "))}</span>` : ""}`;
    }
    tStats = 0;
  }

  function cursorNoMapa(x) {
    if (cfg.x === "canal") return;
    mapa.marcadores = x === null ? [] : sessoesMapa.map((s, k) => ({ trilha: k, i: LAV.Plot.maisProximo(xDe(s), x) }));
    mapa.sujo = true;
  }

  function estatisticas() {
    const linhas = [];
    for (const p of plots) {
      const [v0, v1] = p.intervalo(); // entre as marcas A e B, se houver; senao o trecho na tela
      for (const s of p.series) {
        if (s.fraca) continue;
        const ys = s.normalizado ? s.yOriginal : s.ys;
        let n = 0, soma = 0, soma2 = 0, mn = Infinity, mx = -Infinity;
        for (let i = 0; i < ys.length; i++) {
          const x = s.xs[i], y = ys[i];
          if (Number.isNaN(y) || x < v0 || x > v1) continue;
          n++; soma += y; soma2 += y * y; if (y < mn) mn = y; if (y > mx) mx = y;
        }
        const m = soma / n, dp = Math.sqrt(Math.max(0, soma2 / n - m * m));
        const q = s.sessao.qualidade[s.canal], c = s.casas;
        linhas.push(`<tr><td><span class="ponto-estado" style="background:${LAV.tema.serie(s.cor)}"></span> ${LAV.esc(s.nome)}</td>
          <td class="num">${n}</td><td class="num">${n ? mn.toFixed(c) : "—"}</td><td class="num">${n ? m.toFixed(c) : "—"}</td><td class="num">${n ? mx.toFixed(c) : "—"}</td>
          <td class="num">${n ? dp.toFixed(c) : "—"}</td><td>${s.unidadeReal ?? s.unidade}</td><td class="num">${LAV.fmt(q?.taxaAtualizacao, 1)}</td>
          <td>${LAV.seloEstado(LAV.variavel[s.canal].estado)}</td></tr>`);
      }
    }
    el.querySelector("#stats").innerHTML = linhas.length ? `<table><thead><tr><th>Série</th><th class="num">n</th><th class="num">mín</th><th class="num">média</th>
      <th class="num">máx</th><th class="num">desvio</th><th>unid.</th><th class="num">atualiz. (Hz)</th><th>estado</th></tr></thead><tbody>${linhas.join("")}</tbody></table>`
      : '<div class="vazio">—</div>';
  }

  function exportarPNG() {
    const cs = plots.map((p) => p.canvas);
    const W = Math.max(...cs.map((c) => c.width)), H = cs.reduce((a, c) => a + c.height, 0);
    const out = document.createElement("canvas"); out.width = W; out.height = H;
    const g = out.getContext("2d"); g.fillStyle = LAV.tema.c("fundo"); g.fillRect(0, 0, W, H);
    let y = 0; for (const c of cs) { g.drawImage(c, 0, y); y += c.height; }
    const a = document.createElement("a"); a.href = out.toDataURL("image/png"); a.download = "analise_lav.png"; a.click();
  }

  function exportarCSV() {
    const linhas = ["serie,ensaio,canal,unidade,x_tipo,x,y_exibido,y_bruto"];
    for (const p of plots) {
      const [v0, v1] = p.vista || p._dominioX();
      for (const s of p.series) {
        if (s.fraca) continue;
        const bruto = s.sessao.canais[s.canal], ys = s.normalizado ? s.yOriginal : s.ys;
        for (let i = 0; i < ys.length; i++) {
          const x = s.xs[i];
          if (x < v0 || x > v1) continue;
          linhas.push(`"${s.nome}","${s.sessao.nome}",${s.canal},${s.unidadeReal ?? s.unidade},${cfg.x},${x},${Number.isNaN(ys[i]) ? "" : ys[i]},${Number.isNaN(bruto[i]) ? "" : bruto[i]}`);
        }
      }
    }
    LAV.baixar("analise_trecho.csv", linhas.join("\n"), "text/csv");
  }

  return {
    titulo: "Análises", icone: "grafico", ordem: 4, montar,
    desmontar() { plots.forEach((p) => p.destruir()); plots = []; chavesPaineis = ""; mapa = null; },
    quadro() {
      const agora = performance.now();
      if (cfg.aoVivo && LAV.vivo.versao() !== versaoVivo && agora - tVivo > 500) { // conta tambem o ESP32 (antes so os sensores do Pi atualizavam)
        versaoVivo = LAV.vivo.versao(); tVivo = agora;
        vivo = LAV.sessoes.doVivo();
        // a lista de canais muda quando um canal novo comeca a chegar (antes so era montada
        // uma vez, as vezes antes de chegar dado: todos os canais ficavam desabilitados)
        const k = Object.keys(vivo.canais).sort().join(",");
        if (k !== canaisVivo) { canaisVivo = k; lado(); }
        atualizar(false);
      }
      plots.forEach((p) => p.desenhar());
      mapa?.desenhar();
      if (agora - tStats > 400) { tStats = agora; estatisticas(); }
    },
  };
})();
