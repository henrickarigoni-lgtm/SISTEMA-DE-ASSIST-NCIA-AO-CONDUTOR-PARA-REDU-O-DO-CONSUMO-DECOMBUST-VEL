// =====================================================================================
// APP: menu lateral + rotas (#/tela/subtela). Cada tela se registra em LAV.telas:
//   LAV.telas.id = { titulo, icone, ordem, montar(el, sub), desmontar?(), quadro?() }
// quadro() e chamado a cada frame so para a tela aberta (graficos desenham so se mudou).
// =====================================================================================
"use strict";

LAV.telas = {};
// Icones em SVG (o Pi nao tem fonte de emoji). Traco na cor do texto.
LAV.ICONES = {
  ajustes: '<path d="M4 6h10M18 6h2M4 12h4M12 12h8M4 18h12M20 18h0"/><circle cx="16" cy="6" r="2"/><circle cx="10" cy="12" r="2"/><circle cx="18" cy="18" r="2"/>',
  mapa: '<path d="M12 21s-6-5.5-6-11a6 6 0 0 1 12 0c0 5.5-6 11-6 11z"/><circle cx="12" cy="10" r="2.2"/>',
  pulso: '<path d="M3 12h4l2-6 4 12 2-6h6"/>',
  grafico: '<path d="M4 4v16h16"/><path d="M7 15l4-5 3 3 5-7"/>',
  can: '<rect x="3" y="6" width="18" height="12" rx="2"/><path d="M7 10v4M11 10v4M15 10v4M3 12H1M23 12h-2"/>',
  som: '<path d="M4 9v6h4l5 4V5L8 9H4z"/><path d="M16 8.5a5 5 0 0 1 0 7M18.5 6a8.5 8.5 0 0 1 0 12"/>',
  painel: '<path d="M4 17a8 8 0 1 1 16 0"/><path d="M12 17l4-5"/><circle cx="12" cy="17" r="1.2"/>',
  sol: '<circle cx="12" cy="12" r="4"/><path d="M12 2v2M12 20v2M4.9 4.9l1.4 1.4M17.7 17.7l1.4 1.4M2 12h2M20 12h2M4.9 19.1l1.4-1.4M17.7 6.3l1.4-1.4"/>',
  lua: '<path d="M20 14.5A8 8 0 1 1 9.5 4a6.5 6.5 0 0 0 10.5 10.5z"/>',
  pasta: '<path d="M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"/>',
};
LAV.icone = (n) => `<svg viewBox="0 0 24 24" width="18" height="18" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round">${LAV.ICONES[n] || ""}</svg>`;
LAV.h = (html) => { const t = document.createElement("template"); t.innerHTML = html.trim(); return t.content.firstElementChild; };
LAV.esc = (s) => String(s ?? "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);
LAV.fmt = (v, casas = 2) => (v === null || v === undefined || Number.isNaN(v) ? "—" : Number(v).toFixed(casas));
LAV.seloEstado = (estado) => { const e = LAV.ESTADOS[estado] || { rotulo: estado, cor: "#999" }; return `<span class="selo" style="background:${e.cor}">${e.rotulo}</span>`; };

LAV.app = (() => {
  let atual = null, rota = "";
  const el = () => document.getElementById("tela");

  function menu() {
    const nav = document.getElementById("nav");
    nav.innerHTML = Object.entries(LAV.telas).sort((a, b) => a[1].ordem - b[1].ordem)
      .map(([id, t]) => `<a href="#/${id}" data-id="${id}"><span class="ic">${LAV.icone(t.icone)}</span><span class="txt">${t.titulo}</span></a>`).join("") + '<span class="indicador"></span>';
  }

  function abrir() {
    // rota pelo #/tela/sub; ?tela=... vale quando o lancador perde o "#" (ex.: --app no Pi)
    if (!location.hash && new URLSearchParams(location.search).get("tela")) history.replaceState(null, "", "#/" + new URLSearchParams(location.search).get("tela"));
    const [id, sub] = location.hash.replace(/^#\/?/, "").split("/");
    const destino = LAV.telas[id] ? id : "caracterizacao";
    if (`${destino}/${sub}` === rota) return;
    if (atual && atual.id !== destino) atual.t.desmontar?.();
    rota = `${destino}/${sub}`;
    const t = LAV.telas[destino];
    document.querySelectorAll("#nav a").forEach((a) => a.classList.toggle("ativo", a.dataset.id === destino));
    moverIndicador();
    if (!atual || atual.id !== destino || !t.trocarSub) { el().innerHTML = ""; t.montar(el(), sub); }
    else t.trocarSub(sub);
    atual = { id: destino, t };
    document.title = `${t.titulo} — LAV Telemetria`;
  }

  // indicador do menu desliza ate o item ativo (so transform/height)
  function moverIndicador() {
    const a = document.querySelector("#nav a.ativo"), ind = document.querySelector("#nav .indicador");
    if (!a || !ind) return;
    ind.style.height = a.offsetHeight + "px";
    ind.style.transform = `translateY(${a.offsetTop}px)`;
  }

  function status() {
    const p = document.getElementById("st-ponto"), tx = document.getElementById("st-texto"), tz = document.getElementById("st-taxa");
    LAV.conexao.aoMudarEstado((e) => {
      const semDados = e.conectado && (e.ultimoMs === null || (performance.now() - e.ultimoMs) / 1000 > LAV.conexao.SEM_DADOS_S);
      p.classList.toggle("ok", e.conectado && !semDados);
      p.classList.toggle("aviso", semDados); // conectado, mas nada chegando: amarelo
      tx.innerHTML = (LAV.conexao.DEMO ? '<span class="selo-sim">SIMULADO</span> ' : "") + LAV.esc(LAV.conexao.resumo());
      tz.textContent = e.conectado ? `${e.taxa} amostras/s · ${e.total} recebidas` : "";
    });
  }

  function iniciar() {
    menu(); status();
    const m = document.getElementById("menu");
    if (LAV.prefs.ler("menuRecolhido", false)) m.classList.add("recolhido");
    document.getElementById("recolher").onclick = () => { m.classList.toggle("recolhido"); LAV.prefs.salvar("menuRecolhido", m.classList.contains("recolhido")); };
    addEventListener("resize", moverIndicador);
    // tema: claro <-> escuro; remonta a tela para os graficos/mapas redesenharem com as cores novas
    const bt = document.getElementById("tema");
    const rotTema = () => { const claro = LAV.tema.atual === "claro"; bt.innerHTML = LAV.icone(claro ? "lua" : "sol") + `<span class="txt">${claro ? "Fundo escuro" : "Fundo claro"}</span>`; };
    rotTema();
    bt.onclick = () => { LAV.tema.alternar(); rotTema(); LAV.app.recarregar(); };
    addEventListener("hashchange", abrir);
    abrir();
    LAV.conexao.iniciar();
    // ?ensaio=caminho.csv (pode repetir): abre ensaios ao iniciar, para compartilhar um link pronto
    const ensaios = new URLSearchParams(location.search).getAll("ensaio");
    (async () => {
      for (const url of ensaios) {
        try { LAV.sessoes.deCSV(url.split("/").pop(), await (await fetch(url)).text()); } catch (e) { console.error("ensaio", url, e); }
      }
      if (ensaios.length) LAV.app.recarregar();
    })();
    const quadro = () => { try { atual?.t.quadro?.(); } catch (e) { console.error(e); } requestAnimationFrame(quadro); };
    requestAnimationFrame(quadro);
  }
  return { iniciar, recarregar: () => { rota = ""; abrir(); } };
})();
