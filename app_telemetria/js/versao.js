// =====================================================================================
// NOVA VERSAO: a janela do Pi fica aberta por horas e continua com o codigo antigo na memoria
// depois de uma publicacao. Este modulo le versao.json ao abrir e de novo a cada minuto; se
// a versao publicada mudou, mostra um aviso com "Recarregar".
//  - recarrega SOZINHO depois de 60 s so se nao houver nada na memoria que se perderia
//    (ensaios abertos ou rota sendo desenhada no mapa); senao espera o clique
//  - recarregar usa ?abertura=<hora> para o navegador nao reaproveitar index.html do cache
// versao.json e gravado pelo tools/empacotar.py (commit + data). No staging vale "dev".
// =====================================================================================
"use strict";

LAV.versao = (() => {
  const INTERVALO_MS = 60000, AUTO_S = 60;
  let atual = null, nova = null, timerAuto = null;
  const api = { atual: () => atual, nova: () => nova, verificar, recarregar, podeAuto };

  async function ler() {
    const r = await fetch(`versao.json?t=${Date.now()}`, { cache: "no-store" });
    if (!r.ok) return null;
    return (await r.json()).versao || null;
  }

  // nada a perder: sem ensaios em memoria e sem rota nao salva no editor
  function podeAuto() {
    return !(LAV.sessoes?.lista.length) && !document.querySelector(".leaflet-marker-icon");
  }

  function urlNova() {
    const q = new URLSearchParams(location.search);
    q.set("abertura", String(Math.floor(Date.now() / 1000)));
    return `${location.pathname}?${q}${location.hash}`;
  }
  function recarregar() { location.replace(urlNova()); }

  function aviso(v) {
    if (document.getElementById("aviso-versao")) return;
    let falta = AUTO_S;
    const el = LAV.h(`<div id="aviso-versao" role="status" style="position:fixed;right:16px;bottom:16px;z-index:2000;max-width:360px;
        background:var(--painel);border:2px solid var(--acento);border-radius:10px;padding:12px 14px;box-shadow:0 6px 24px rgba(0,0,0,.5)">
      <b>Nova versão publicada</b>
      <div class="pequeno fraco" style="margin:4px 0 8px">Esta janela ainda roda a versão ${LAV.esc(atual)}; a publicada é ${LAV.esc(v)}.
        <span id="aviso-versao-auto"></span></div>
      <div class="linha"><button class="primario" id="aviso-versao-ok">Recarregar agora</button><button id="aviso-versao-depois">Depois</button></div></div>`);
    document.body.appendChild(el);
    el.querySelector("#aviso-versao-ok").onclick = recarregar;
    el.querySelector("#aviso-versao-depois").onclick = () => { clearInterval(timerAuto); el.remove(); };
    const txt = el.querySelector("#aviso-versao-auto");
    timerAuto = setInterval(() => {
      if (!podeAuto()) { txt.textContent = "Há dados abertos nesta janela: recarregue quando puder."; return; }
      falta--;
      txt.textContent = `Recarrega sozinha em ${falta} s (nada aberto que se perca).`;
      if (falta <= 0) { clearInterval(timerAuto); recarregar(); }
    }, 1000);
  }

  async function verificar() {
    try {
      const v = await ler();
      if (!v) return null;
      if (atual === null) atual = v;
      else if (v !== atual && v !== nova) { nova = v; aviso(v); }
      return v;
    } catch { return null; } // sem rede: tenta no proximo minuto
  }

  api.iniciar = () => { verificar(); setInterval(verificar, INTERVALO_MS); };
  return api;
})();
