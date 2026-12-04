// =====================================================================================
// AO VIVO: cartoes com o ultimo valor de cada canal que esta chegando (sensores do Pi +
// ESP32: CAN interno e OBD) e GRAFICOS em tempo real dos canais selecionados.
//  - clique num cartao = liga/desliga o canal no grafico (cores = cor do cartao)
//  - um painel por unidade, mesmo eixo de tempo: os dois barramentos aparecem juntos
//  - segue o tempo real; zoom/arrasto pausa; duplo clique volta a seguir
//  - cada canal desenha no SEU horario de chegada (taxas diferentes nao sao misturadas)
// =====================================================================================
"use strict";

LAV.telas.aovivo = (() => {
  const VELHO = 2; // s sem dado novo = parado
  let el = null, plots = [], chaves = "", seguir = true, versao = -1, tCards = 0, tGraf = 0, ultimoValor = {}, tMudou = {};
  let sel = LAV.prefs.ler("aovivo.sel", ["rpm_motor", "acelerador", "veloc_hall"]);
  let janelaS = LAV.prefs.ler("aovivo.janela", 60);

  // cor presa ao CANAL (posicao livre mais baixa da paleta): desligar um canal nao repinta os outros
  const slots = new Map();
  const corDe = (id) => { if (!slots.has(id)) { const u = new Set(slots.values()); let k = 0; while (u.has(k) && k < 8) k++; slots.set(id, k % 8); } return LAV.tema.serie(slots.get(id)); };
  const grupoFonte = (u) => (!u ? "outros" : u.fonte === "pi" ? "Sensores do Pi" : u.fonte.startsWith("esp32/interno") ? "CAN interno (ESP32)" : u.fonte.startsWith("esp32/obd") ? "OBD / UDS (ESP32)" : u.fonte.startsWith("esp32/analog") ? "Analógicos do ESP32 (MAP, bico)" : u.fonte);

  function montar(alvo) {
    el = alvo;
    plots.forEach((p) => p.destruir()); plots = []; chaves = ""; versao = -1;
    estrutura = ""; nos = {};
    el.innerHTML = `<div class="linha" style="justify-content:space-between">
        <div><h1>Ao Vivo</h1><p class="sub" style="margin:0">Clique nos cartões para ver os gráficos. Sensores do Pi, CAN interno e OBD no mesmo eixo de tempo.</p></div>
        <div class="linha pequeno">Janela:
          ${[30, 60, 300].map((s) => `<label><input type="radio" name="jan" value="${s}" ${s === janelaS ? "checked" : ""}> ${s < 60 ? s + " s" : s / 60 + " min"}</label>`).join("")}
          <button id="limpasel">Limpar seleção</button></div></div>
      <div id="graf" style="display:flex;flex-direction:column;gap:8px;margin:10px 0"></div>
      <div id="barra" class="pequeno fraco"></div>
      <div id="cards"></div>`;
    el.querySelectorAll("input[name=jan]").forEach((r) => (r.onchange = () => { janelaS = +r.value; LAV.prefs.salvar("aovivo.janela", janelaS); seguir = true; tGraf = 0; }));
    el.querySelector("#limpasel").onclick = () => { sel = []; slots.clear(); salvarSel(); };
    el.querySelector("#cards").addEventListener("click", (e) => {
      const c = e.target.closest("[data-canal]");
      if (!c) return;
      const id = c.dataset.canal;
      sel = sel.includes(id) ? sel.filter((x) => x !== id) : [...sel, id];
      if (!sel.includes(id)) slots.delete(id);
      salvarSel();
    });
  }
  function salvarSel() { LAV.prefs.salvar("aovivo.sel", sel); chaves = ""; tCards = tGraf = 0; }

  // Cartoes criados UMA vez por canal e atualizados no lugar (achado 10): refazer com innerHTML a
  // cada 500 ms perdia o toque que caia na troca (tela do Pi). So a estrutura (grupos/canais
  // presentes) e refeita, e so quando muda.
  let estrutura = "", nos = {};
  function cartoes() {
    const agora = performance.now();
    const grupos = {}, dados = {};
    for (const v of LAV.VARIAVEIS) {
      const u = LAV.vivo.ultimo(v.id);
      if (!u) continue;
      if (ultimoValor[v.id] !== u.v) { ultimoValor[v.id] = u.v; tMudou[v.id] = agora; }
      (grupos[grupoFonte(u)] ||= []).push(v.id);
      dados[v.id] = u;
    }
    const box = el.querySelector("#cards");
    const ordem = ["Sensores do Pi", "CAN interno (ESP32)", "OBD / UDS (ESP32)", "Analógicos do ESP32 (MAP, bico)"];
    const nomes = Object.keys(grupos).sort((a, b) => (ordem.indexOf(a) + 9) % 9 - (ordem.indexOf(b) + 9) % 9);
    const chave = nomes.map((g) => g + ":" + grupos[g].join(",")).join("|");
    if (chave !== estrutura) {
      estrutura = chave; nos = {};
      box.innerHTML = nomes.length ? nomes.map((g) => `<h2>${g}</h2><div class="grade cartoes-vivo">${grupos[g].map((id) => `<div class="cartao cartao-canal" data-canal="${id}">
          <div class="fraco pequeno"><span class="ponto-estado" data-p></span><span data-r></span></div>
          <div class="valor-vivo"><span data-v></span> <span class="fraco pequeno" data-u></span></div>
          <div class="pequeno fraco" data-e></div></div>`).join("")}</div>`).join("")
        : `<div class="vazio">Nenhum dado chegando. ${LAV.conexao.DEMO ? "" : 'Para testar sem a moto: <a href="?demo=1#/aovivo">modo simulado</a>.'}</div>`;
      box.querySelectorAll("[data-canal]").forEach((c) => {
        nos[c.dataset.canal] = { c, p: c.querySelector("[data-p]"), r: c.querySelector("[data-r]"), v: c.querySelector("[data-v]"), u: c.querySelector("[data-u]"), e: c.querySelector("[data-e]"), txt: {} };
      });
    }
    const por = (n, k, t) => { if (n.txt[k] !== t) { n.txt[k] = t; n[k].innerHTML = t; } }; // so toca no DOM se mudou
    for (const [id, u] of Object.entries(dados)) {
      const n = nos[id]; if (!n) continue;
      const v = LAV.variavel[id], parado = (agora - (tMudou[id] || agora)) / 1000, fora = !LAV.naFaixa(id, u.v), ativo = sel.includes(id);
      n.c.classList.toggle("sel", ativo);
      n.c.classList.toggle("parado", parado > VELHO);
      n.c.style.borderColor = ativo ? corDe(id) : "";
      n.p.style.background = ativo ? corDe(id) : "transparent";
      n.v.classList.toggle("fora", fora);
      por(n, "r", LAV.esc(v.rotulo) + (u.simulado ? ' <span class="selo-sim">SIM</span>' : ""));
      por(n, "v", u.v.toFixed(v.casas ?? 2));
      por(n, "u", LAV.esc(v.unidade || ""));
      por(n, "e", `${v.tipo || ""} · ${parado > VELHO ? `parado há ${parado.toFixed(0)} s` : "atualizando"}${fora ? " · fora da faixa" : ""}${u.nFontes > 1 ? ` · ${u.nFontes} fontes (${LAV.esc(u.fonte)}${u.simulado ? ", simulada" : ""})` : ""}`);
    }
  }

  function graficos() {
    const ativos = sel.filter((id) => LAV.variavel[id] && LAV.vivo.ultimo(id));
    const porUnidade = new Map();
    for (const id of ativos) { const u = LAV.variavel[id].unidade || id; if (!porUnidade.has(u)) porUnidade.set(u, []); porUnidade.get(u).push(id); }
    const k = [...porUnidade.keys()].join("|");
    if (k !== chaves) {
      plots.forEach((p) => p.destruir());
      const box = el.querySelector("#graf");
      box.innerHTML = porUnidade.size ? "" : '<div class="cartao vazio">Selecione cartões abaixo para ver os gráficos em tempo real.</div>';
      plots = [...porUnidade.keys()].map((_, i, arr) => {
        const d = LAV.h(`<div class="cartao" style="padding:6px"><canvas style="width:100%;height:${porUnidade.size > 2 ? 170 : 230}px;display:block"></canvas></div>`);
        box.appendChild(d);
        return new LAV.Plot(d.querySelector("canvas"), { grupo: "aovivo", eixoX: i === arr.length - 1, aoVistaUsuario: (v) => { seguir = v === null; } });
      });
      chaves = k;
    }
    const agora = LAV.vivo.agoraS();
    [...porUnidade.values()].forEach((ids, i) => {
      const series = ids.map((id) => {
        const v = LAV.variavel[id], s = LAV.vivo.serie(id, (seguir ? janelaS : 300) * 1000 + 2000);
        return { nome: v.rotulo, cor: corDe(id), xs: s.xs, ys: s.ys, eixo: v.unidade || id, unidade: v.unidade, casas: v.casas ?? 2, quebra: Math.max(1, LAV.Plot.quebraDe(s.xs)) };
      });
      plots[i].definir({ series, eixoX: { tipo: "tempo" } }, true);
      if (seguir) plots[i].seguir([agora - janelaS, agora]);
    });
    el.querySelector("#barra").innerHTML = plots.length ? (seguir ? "▶ seguindo o tempo real · roda/arrastar pausa" : '<span style="color:var(--acento)">⏸ pausado</span> · duplo clique no gráfico volta ao tempo real') : "";
  }

  function quadro() {
    if (!el) return;
    const agora = performance.now();
    const v = LAV.vivo.versao();
    if (agora - tCards > 500) { tCards = agora; cartoes(); }
    if (v !== versao && agora - tGraf > 100) { versao = v; tGraf = agora; graficos(); }
    plots.forEach((p) => p.desenhar());
  }

  return { titulo: "Ao Vivo", icone: "pulso", ordem: 3, montar, quadro, desmontar() { plots.forEach((p) => p.destruir()); plots = []; el = null; } };
})();
