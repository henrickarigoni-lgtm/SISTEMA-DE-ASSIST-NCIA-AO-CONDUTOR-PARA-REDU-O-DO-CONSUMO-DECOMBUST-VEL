// =====================================================================================
// ENSAIOS E DADOS: carregar ensaios (CSV), capturar o ao vivo, e o CATALOGO DE CANAIS
// com estado, taxa nominal e taxa OBSERVADA em cada ensaio.
// =====================================================================================
"use strict";

LAV.telas.ensaios = (() => {
  // exemplos locais (so existem no ambiente de desenvolvimento, nao no Pi)
  // Exemplos: lista em exemplos/indice.json (staging aponta para a pasta do Lucas; o pacote
  // gerado por tools/empacotar.py reescreve com as copias locais). Uma requisicao so, sem 404.
  let selecionada = null;

  function montar(el) {
    const ss = LAV.sessoes.lista;
    if (!ss.find((s) => s.id === selecionada)) selecionada = ss[0]?.id || null;
    const s = LAV.sessoes.obter(selecionada);
    el.innerHTML = `<h1>Ensaios e Dados</h1>
      <p class="sub">Ensaios abertos ficam só na memória desta aba. Os arquivos originais não são alterados.</p>
      <div class="cartao linha">
        <button class="primario" id="abrir">Abrir CSV…</button><input id="arq" type="file" accept=".csv,.txt,text/csv,text/plain" multiple hidden>
        <button id="cap">Capturar ao vivo (últimos ~5 min)</button>
        <span id="exemplos" class="linha"></span>
        <span id="msg" class="fraco pequeno"></span>
      </div>
      <h2>Ensaios abertos</h2>
      <div class="cartao">${ss.length ? `<table><thead><tr><th></th><th>Nome</th><th>Origem</th><th class="num">Amostras</th><th class="num">Duração</th><th>Distância</th><th>Conversões</th><th></th></tr></thead><tbody>
        ${ss.map((x) => `<tr><td><input type="radio" name="s" value="${x.id}" ${x.id === selecionada ? "checked" : ""}></td>
          <td><span class="ponto-estado" style="background:${LAV.tema.serie(x.cor)}"></span> ${LAV.esc(x.nome)}</td>
          <td>${x.origem === "simulado" ? '<span class="selo-sim">SIMULADO</span>' : x.origem}<div class="fraco pequeno">${LAV.esc(LAV.importar?.NOMES_FORMATO[x.formato] || x.formato || "")}</div></td>
          <td class="num">${x.n}</td><td class="num">${(x.duracao / 60).toFixed(1)} min</td>
          <td class="pequeno">${x.dist ? (x.dist[x.n - 1] / 1000).toFixed(2) + " km" : "—"} <span class="fraco">(${LAV.esc(x.distFonte)})</span>${x.gps ? `<div class="pequeno" style="color:var(--aviso)">GPS ${x.gps.taxaFixHz?.toFixed(1)} Hz · ${x.gps.pctRepetido?.toFixed(0)}% repetido</div>` : ""}</td>
          <td class="pequeno">${x.conversoes.map(LAV.esc).join("<br>") || "—"}</td>
          <td><button data-rm="${x.id}">Fechar</button></td></tr>`).join("")}</tbody></table>`
      : '<div class="vazio">Nenhum ensaio aberto.</div>'}</div>
      <div class="linha" style="justify-content:space-between"><h2>Catálogo de canais${s ? ` — qualidade em "${LAV.esc(s.nome)}"` : ""}</h2>
        <button id="expcat">Exportar catálogo (CSV)</button></div>
      <div class="cartao" style="overflow:auto">${tabelaCanais(s)}</div>
      <p class="fraco pequeno">Taxa de atualização conta só mudanças de valor: um canal gravado a 100 Hz que repete o
      mesmo número tem taxa real menor. "Fora da faixa" marca valores implausíveis sem apagá-los.</p>`;
    const $ = (q) => el.querySelector(q);
    const msg = (t) => ($("#msg").textContent = t);
    $("#abrir").onclick = () => $("#arq").click();
    $("#arq").onchange = async (e) => {
      for (const f of e.target.files) {
        msg(`lendo ${f.name}…`);
        try { const t0 = performance.now(); LAV.sessoes.deArquivo(f.name, await f.text()); msg(`${f.name}: ${Math.round(performance.now() - t0)} ms`); }
        catch (err) { msg(`${f.name}: ${err.message}`); }
      }
      LAV.app.recarregar();
    };
    $("#cap").onclick = () => {
      if (LAV.dados.tamanho() < 2) return msg("sem dados ao vivo ainda (backend desconectado?)");
      LAV.sessoes.doAoVivo(); LAV.app.recarregar();
    };
    el.querySelectorAll("input[name=s]").forEach((r) => (r.onchange = () => { selecionada = r.value; LAV.app.recarregar(); }));
    el.querySelectorAll("[data-rm]").forEach((b) => (b.onclick = () => { LAV.sessoes.remover(b.dataset.rm); LAV.app.recarregar(); }));
    $("#expcat").onclick = () => LAV.baixar("catalogo_canais.csv", catalogoCSV(s), "text/csv");
    fetch("exemplos/indice.json", { cache: "no-cache" }).then((r) => (r.ok ? r.json() : { exemplos: [] })).then(({ exemplos = [] }) => {
      for (const ex of exemplos) {
        const b = LAV.h(`<button>Exemplo: ${LAV.esc(ex.nome)}</button>`);
        b.onclick = async () => {
          msg("baixando…");
          const t0 = performance.now();
          try {
            const r = await fetch(ex.url);
            if (!r.ok) throw new Error(`HTTP ${r.status} em ${ex.url}`);
            LAV.sessoes.deArquivo(ex.nome, await r.text());
            msg(`${Math.round(performance.now() - t0)} ms`);
            LAV.app.recarregar();
          } catch (e) { msg(`${ex.nome}: ${e.message}`); }
        };
        $("#exemplos").appendChild(b);
      }
    }).catch(() => {});
  }

  function tabelaCanais(s) {
    return `<table><thead><tr><th>Canal</th><th>Unid.</th><th>Fonte</th><th>Tipo</th><th>Estado</th><th>Taxa nominal</th>
      ${s ? '<th class="num">Amostragem (Hz)</th><th class="num">Atualização (Hz)</th><th class="num">% repetido</th><th class="num">% sem dado</th><th class="num">% fora da faixa</th>' : ""}
      <th>Observação</th></tr></thead><tbody>
      ${LAV.VARIAVEIS.map((v) => {
        const q = s?.qualidade[v.id];
        const fora = q && q.pctFora > 0;
        return `<tr><td>${v.rotulo}<div class="fraco pequeno">${v.id}</div></td><td>${v.unidade}</td>
          <td class="pequeno">${LAV.FONTES[v.fonte] || v.fonte || "—"}</td><td>${v.tipo || "—"}</td><td>${LAV.seloEstado(v.estado)}</td>
          <td class="pequeno">${typeof v.taxa === "number" ? v.taxa + " Hz" : v.taxa || "—"}</td>
          ${s ? (q ? `<td class="num">${LAV.fmt(q.taxaAmostra, 1)}</td><td class="num">${LAV.fmt(q.taxaAtualizacao, 1)}</td>
            <td class="num">${LAV.fmt(q.pctRepetido, 0)}</td><td class="num">${LAV.fmt(q.pctNulo, 0)}</td>
            <td class="num" style="${fora ? "color:var(--erro)" : ""}">${LAV.fmt(q.pctFora, 1)}</td>`
            : '<td colspan="5" class="fraco pequeno">ausente neste ensaio</td>') : ""}
          <td class="pequeno">${LAV.esc(v.obs || "")}</td></tr>`;
      }).join("")}</tbody></table>`;
  }

  function catalogoCSV(s) {
    const cab = ["id", "rotulo", "unidade", "fonte", "tipo", "estado", "taxa_nominal", "faixa_min", "faixa_max"];
    if (s) cab.push("ensaio", "amostragem_hz", "atualizacao_hz", "pct_repetido", "pct_sem_dado", "pct_fora_faixa");
    cab.push("observacao");
    const q = (x) => `"${String(x ?? "").replace(/"/g, '""')}"`;
    const linhas = LAV.VARIAVEIS.map((v) => {
      const r = [v.id, v.rotulo, v.unidade, LAV.FONTES[v.fonte] || v.fonte, v.tipo, v.estado, v.taxa, v.faixa?.[0], v.faixa?.[1]];
      if (s) { const k = s.qualidade[v.id]; r.push(s.nome, ...(k ? [k.taxaAmostra, k.taxaAtualizacao, k.pctRepetido, k.pctNulo, k.pctFora].map((x) => x?.toFixed(2)) : ["", "", "", "", ""])); }
      r.push(v.obs);
      return r.map(q).join(",");
    });
    return [cab.join(","), ...linhas].join("\n");
  }

  return { titulo: "Ensaios e Dados", icone: "pasta", ordem: 5, montar, catalogoCSV };
})();
