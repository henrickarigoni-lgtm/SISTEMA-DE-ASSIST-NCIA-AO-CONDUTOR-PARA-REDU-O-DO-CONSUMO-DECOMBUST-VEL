// =====================================================================================
// CAN E OBD: escolher o que o ESP32 pergunta no OBD (DIDs por ECU) e quais IDs do CAN
// interno decodificar; ligar um barramento, o outro ou os dois; ver o que chega de cada.
// A configuracao vai para a ponte do ESP32 (pi/ponte_esp32.py) pelo evento "send"
// ({ tipo: "can_config", ... }) e pode ser exportada como did_lista.h para o firmware.
// =====================================================================================
"use strict";

LAV.telas.can = (() => {
  const PADRAO = { barramentos: ["obd", "interno"], periodo_ms: 0, dids: LAV.CAN.presets["MPC mínimo"].map(([e, d]) => `${e}:${d}`), ids: ["110", "10C", "190", "194", "293", "130"] };
  let cfg = { ...PADRAO, ...LAV.prefs.ler("can.cfg", {}) };
  let el = null, ecuAba = "DME", busca = "", soConfirmados = true, tStat = 0, ultimaResp = null;

  const salvar = () => LAV.prefs.salvar("can.cfg", cfg);
  const hex = (n) => n.toString(16).toUpperCase().padStart(3, "0");

  function cicloMs() { // tempo de uma volta completa de perguntas (Rel. 007)
    return cfg.dids.reduce((s, k) => { const d = LAV.CAN.dids.find((x) => `${x.ecu}:${x.did}` === k); return s + (d ? LAV.CAN.rttMs(d.bytes) : 0); }, 0);
  }

  function montar(alvo) {
    el = alvo;
    const B = LAV.CAN.barramentos;
    el.innerHTML = `<h1>CAN e OBD</h1>
      <div class="grade" style="grid-template-columns:1fr 1fr">
        ${["obd", "interno"].map((b) => `<div class="cartao">
          <label style="font-weight:600"><input type="checkbox" data-bus="${b}" ${cfg.barramentos.includes(b) ? "checked" : ""}> ${B[b].nome}</label>
          <div class="pequeno fraco" style="margin:4px 0">${B[b].resumo}</div>
          <div class="pequeno" id="st-${b}">—</div></div>`).join("")}
      </div>
      <div class="dica">Cada ESP32 escuta um barramento. Para os dois ao mesmo tempo são precisos dois ESP32.</div>
      <div class="grade can-grade" style="margin-top:6px">
        <div class="cartao">
          <div class="linha" style="justify-content:space-between"><b>Dados pedidos no OBD</b>
            <span class="pequeno" id="ciclo"></span></div>
          <div class="linha" style="margin:6px 0">
            ${Object.keys(LAV.CAN.ecus).map((e) => `<button data-ecu="${e}" class="${e === ecuAba ? "primario" : ""}">${LAV.CAN.ecus[e].nome}</button>`).join("")}
          </div>
          <div class="linha"><input id="busca" placeholder="Buscar DID ou sinal (ex.: 6403, rotação, roda)" value="${LAV.esc(busca)}" style="flex:1">
            <label class="pequeno"><input type="checkbox" id="soconf" ${soConfirmados ? "checked" : ""}> só os que respondem no fio</label></div>
          <div class="linha pequeno" style="margin:6px 0">Prontos: ${Object.keys(LAV.CAN.presets).map((p) => `<button data-preset="${p}">${p}</button>`).join("")}
            <button id="nenhum">Nenhum</button></div>
          <div id="lista" style="max-height:46vh;overflow:auto"></div>
        </div>
        <div>
          <div class="cartao"><b>CAN interno: o que mostrar</b>
            <div id="ids" style="max-height:34vh;overflow:auto;margin-top:6px"></div></div>
          <div class="cartao" style="margin-top:10px"><b>Aplicar</b>
            <div class="pequeno fraco" style="margin:4px 0">O ESP32 ainda não recebe esta lista pelo cabo: para gravar nele, exporte o <code>did_lista.h</code>.</div>
            <div class="linha"><button class="primario" id="aplicar">Enviar à ponte</button><button id="exph">Exportar did_lista.h</button><button id="expj">Exportar JSON</button></div>
            <div id="resp" class="pequeno" style="margin-top:6px"></div></div>
        </div>
      </div>`;
    const $ = (q) => el.querySelector(q);
    el.querySelectorAll("[data-bus]").forEach((c) => (c.onchange = () => { cfg.barramentos = [...el.querySelectorAll("[data-bus]:checked")].map((x) => x.dataset.bus); salvar(); }));
    el.querySelectorAll("[data-ecu]").forEach((b) => (b.onclick = () => { ecuAba = b.dataset.ecu; montar(el); }));
    $("#busca").oninput = (e) => { busca = e.target.value; lista(); };
    $("#soconf").onchange = (e) => { soConfirmados = e.target.checked; lista(); };
    el.querySelectorAll("[data-preset]").forEach((b) => (b.onclick = () => { cfg.dids = LAV.CAN.presets[b.dataset.preset].map(([e, d]) => `${e}:${d}`); salvar(); lista(); }));
    $("#nenhum").onclick = () => { cfg.dids = []; salvar(); lista(); };
    $("#aplicar").onclick = aplicar;
    $("#exph").onclick = () => LAV.baixar("did_lista.h", didListaH(), "text/plain");
    $("#expj").onclick = () => LAV.baixar("can_config.json", JSON.stringify(mensagem(), null, 2));
    lista(); idsInternos(); estatisticas();
  }

  function lista() {
    const q = busca.trim().toLowerCase();
    const ds = LAV.CAN.dids.filter((d) => d.ecu === ecuAba && (!soConfirmados || d.estado === "responde" || cfg.dids.includes(`${d.ecu}:${d.did}`))
      && (!q || d.did.toLowerCase().includes(q) || d.tabela.toLowerCase().includes(q) || d.sinais.some((s) => s.nome.toLowerCase().includes(q))));
    el.querySelector("#lista").innerHTML = ds.length ? `<table><thead><tr><th></th><th>DID</th><th>Tabela / sinais</th><th class="num">bytes</th><th class="num">rtt est.</th><th>estado</th></tr></thead><tbody>
      ${ds.map((d) => { const k = `${d.ecu}:${d.did}`; return `<tr><td><input type="checkbox" data-did="${k}" ${cfg.dids.includes(k) ? "checked" : ""}></td>
        <td><b>0x${d.did}</b></td><td>${LAV.esc(d.tabela)}<div class="fraco pequeno">${d.sinais.map((s) => LAV.esc(s.nome)).join(" · ")}</div></td>
        <td class="num">${d.bytes}</td><td class="num">${LAV.CAN.rttMs(d.bytes).toFixed(0)} ms</td>
        <td>${d.estado === "responde" ? '<span class="selo" style="background:#69f0ae">responde</span>' : '<span class="selo" style="background:#90a4ae">não confirmado</span>'}</td></tr>`; }).join("")}</tbody></table>`
      : `<div class="vazio">Nada encontrado${soConfirmados ? " (desmarque “só os que respondem” para ver a tabela inteira do MotoScan)" : ""}.</div>`;
    el.querySelectorAll("[data-did]").forEach((c) => (c.onchange = () => {
      const k = c.dataset.did; cfg.dids = c.checked ? [...new Set([...cfg.dids, k])] : cfg.dids.filter((x) => x !== k); salvar(); resumoCiclo();
    }));
    resumoCiclo();
  }
  function resumoCiclo() {
    const c = cicloMs();
    el.querySelector("#ciclo").innerHTML = cfg.dids.length ? `${cfg.dids.length} dados · cada um atualiza a ≈ <b>${(1000 / c).toFixed(1)} Hz</b>` : "nenhum DID";
  }

  function idsInternos() {
    el.querySelector("#ids").innerHTML = `<table><thead><tr><th></th><th>ID</th><th>ECU</th><th class="num">Hz nom.</th><th class="num">Hz obs.</th><th>sinais</th></tr></thead><tbody>
      ${LAV.CAN.broadcast.map((b) => { const h = hex(b.id); return `<tr title="${LAV.esc(b.obs)}"><td><input type="checkbox" data-id="${h}" ${cfg.ids.includes(h) ? "checked" : ""}></td>
        <td><b>0x${h}</b></td><td class="pequeno">${b.ecu}</td><td class="num">${b.hz}</td><td class="num" data-hz="${h}">—</td>
        <td class="pequeno">${b.sinais.map((s) => s[0]).join(", ") || `<span class="fraco">${b.estado === "nao_aberto" ? "não aberto" : b.estado}</span>`}</td></tr>`; }).join("")}</tbody></table>`;
    el.querySelectorAll("[data-id]").forEach((c) => (c.onchange = () => { const h = c.dataset.id; cfg.ids = c.checked ? [...new Set([...cfg.ids, h])] : cfg.ids.filter((x) => x !== h); salvar(); }));
  }

  function mensagem() {
    return { tipo: "can_config", versao: 1, barramentos: cfg.barramentos, ids_interno: cfg.ids,
      dids: cfg.dids.map((k) => { const [ecu, did] = k.split(":"); return { ecu, alvo: LAV.CAN.ecus[ecu].alvo, did }; }),
      ciclo_estimado_ms: Math.round(cicloMs()), enviado: new Date().toISOString() };
  }
  function aplicar() {
    const ok = LAV.conexao.enviar(mensagem());
    el.querySelector("#resp").innerHTML = ok ? "Enviado. Aguardando confirmação da ponte…" : '<span style="color:var(--aviso)">Sem conexão com o backend (no modo simulado não há ponte). Use “Exportar”.</span>';
  }
  function didListaH() {
    const linhas = cfg.dids.map((k) => { const [ecu, did] = k.split(":"); const d = LAV.CAN.dids.find((x) => x.ecu === ecu && x.did === did); return `    { 0x${LAV.CAN.ecus[ecu].alvo.toString(16).toUpperCase()}, 0x${did}, "${(d?.tabela || "").replace(/"/g, "")}" },  // ${ecu}`; });
    return `// Gerado pelo app LAV (CAN e OBD) em ${new Date().toISOString()}\n// { alvo ISO-TP, DID, nome }  —  ciclo estimado ${Math.round(cicloMs())} ms (Rel. 007: 24,1 ms + 8,25 ms/CF)\n#pragma once\n#include <stdint.h>\ntypedef struct { uint8_t alvo; uint16_t did; const char *nome; } lav_did_t;\nstatic const lav_did_t LAV_DIDS[] = {\n${linhas.join("\n")}\n};\n#define LAV_N_DIDS (sizeof(LAV_DIDS) / sizeof(LAV_DIDS[0]))\n`;
  }

  function estatisticas() {
    for (const b of ["obd", "interno"]) {
      const s = LAV.vivo.barramentos[b], alvo = el.querySelector(`#st-${b}`);
      if (!alvo) continue;
      if (!s) { alvo.innerHTML = '<span class="fraco">nada recebido deste barramento</span>'; continue; }
      const idade = (performance.now() - s.ultimo) / 1000;
      alvo.innerHTML = `${s.simulado ? '<span class="selo-sim">SIMULADO</span> ' : ""}<b style="color:${idade < 2 ? "var(--ok)" : "var(--erro)"}">${idade < 2 ? "recebendo" : `parado há ${idade.toFixed(0)} s`}</b>
        · ${s.msgs} mensagens · ${s.quadrosSeg} quadros/s · ${Object.keys(s.ids).length} IDs vistos`;
    }
    const si = LAV.vivo.barramentos.interno;
    if (si) for (const [id, x] of Object.entries(si.ids)) { const td = el.querySelector(`[data-hz="${id}"]`); if (td) td.textContent = x.hz; }
  }

  LAV.conexao.aoReceberBruto((m) => { // confirmacao da ponte
    if (m?.tipo === "can_config_ok") { ultimaResp = m; const r = el?.querySelector("#resp"); if (r) r.innerHTML = `<span style="color:var(--ok)">Ponte confirmou</span> (${LAV.esc(m.detalhe || "")})`; }
    return false;
  });

  return { titulo: "CAN e OBD", icone: "can", ordem: 3.5, montar,
    quadro() { if (el && performance.now() - tStat > 1000) { tStat = performance.now(); estatisticas(); } }, desmontar() { el = null; } };
})();
