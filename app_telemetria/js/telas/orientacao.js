// =====================================================================================
// ORIENTACAO POR AUDIO (tela). Ligar o som, testar, ajustar regras de seguranca e limiares,
// ver o registro (falada / adiada / suprimida + motivo, se o piloto seguiu) e avaliar.
// =====================================================================================
"use strict";

LAV.telas.orientacao = (() => {
  const O = LAV.orientacao;
  let plotSim = null;
  let el = null, tTabela = 0, assinatura = "", assUltima = "", tentouIndice = false;

  function montar(alvo) {
    el = alvo;
    const c = O.cfg;
    const voz = O.vozDisponivel();
    const ind = O.indice();
    const vozesArq = Object.entries(ind?.vozes || {});
    el.innerHTML = `<h1>Orientação por áudio <span class="selo" style="background:var(--aviso)">protótipo</span></h1>
      <p class="sub">Canal para o MPC falar com o piloto sem que ele olhe a tela. Por enquanto as mensagens vêm de
      <b>regras de teste</b> (não é o MPC). Toda mensagem passa pelas regras de segurança abaixo e fica registrada.</p>
      <div class="grade" style="grid-template-columns:minmax(0,1fr) minmax(0,1fr)">
        <div class="cartao">
          <div class="linha" style="justify-content:space-between">
            <b>Som</b>
            <button id="liga" class="${c.ativo ? "" : "primario"}">${c.ativo ? "Desligar áudio" : "Ativar áudio"}</button></div>
          <div class="pequeno">Estado do som: <b>${LAV.esc(O.estadoAudio())}</b>${O.estadoAudio() === "suspended" ? ' — o navegador bloqueou: clique em "Ativar áudio"' : ""}</div>
          <label class="pequeno" style="display:block;margin-top:6px">Voz das frases (arquivos, funciona offline):
            <select id="vozfr" style="width:100%;margin-top:2px">${vozesArq.length
              ? vozesArq.map(([k, v]) => `<option value="${k}" ${k === O.vozEfetiva() ? "selected" : ""}>${LAV.esc(v.rotulo)} — ${v.frases.length}/${Object.keys(ind.frases).length + Object.keys(ind.pecas || {}).length} arquivos</option>`).join("")
              : '<option value="">nenhum arquivo de frase encontrado</option>'}</select></label>
          <div class="pequeno" style="margin:6px 0">Reserva para frase sem arquivo — voz do navegador: ${voz ? `<b>${LAV.esc(voz)}</b>` : '<span style="color:var(--aviso)">nenhuma instalada — só bipes</span>'}.
            ${c.ativo ? "" : '<br><span class="fraco">O navegador só libera som depois de um clique em “Ativar áudio”.</span>'}</div>
          <label><input type="checkbox" data-k="voz" ${c.voz ? "checked" : ""}> Usar a voz do navegador como reserva</label><br>
          <label style="margin-left:12px"><input type="checkbox" data-k="bipes" ${c.bipes ? "checked" : ""}> Bipes (1 agudo×3 = alerta, 2 = desempenho, 1 grave = informação)</label>
          <label class="pequeno" style="display:block;margin-top:6px">Volume <input type="range" min="0" max="1" step="0.05" data-n="volume" value="${c.volume}"></label>
          <div class="linha" style="margin-top:8px"><button id="t1">Testar alerta</button><button id="t2">Testar orientação</button></div>
        </div>
        <div class="cartao" id="ultima"></div>
      </div>
      <div class="grade" style="grid-template-columns:minmax(0,1fr) minmax(0,1fr);margin-top:10px">
        <div class="cartao"><b>Regras de segurança</b>
          ${num("intervaloMin_s", "Intervalo mínimo entre mensagens", "s", 0, 60, 1)}
          ${num("repetirMin_s", "Não repetir a mesma mensagem por", "s", 0, 300, 5)}
          ${num("idadeMax_s", "Dado mais velho aceito", "s", 0.5, 10, 0.5)}
          ${num("confMin", "Confiança mínima", "", 0, 1, 0.05)}
          ${num("inclMax_graus", "Não falar com inclinação acima de", "°", 5, 60, 1)}
          ${num("desacelMax_ms2", "Não falar com frenagem acima de", "m/s²", 1, 12, 0.5)}
          ${num("adiarMax_s", "Esperar a condução liberar no máximo", "s", 1, 30, 1)}
          <div class="pequeno fraco">Alerta de segurança (prioridade 1) ignora o intervalo e não espera a curva acabar.</div>
        </div>
        <div class="cartao"><b>Regras de teste</b> <span class="pequeno fraco">(substituídas pelo MPC na Fase C)</span>
          <label style="display:block;margin-top:6px"><input type="checkbox" data-r="freio" ${c.regras.freio ? "checked" : ""}> Freio quente: pastilha acima de
            <input type="number" data-l="freio_c" value="${c.limiares.freio_c}" style="width:80px"> °C</label>
          <label style="display:block"><input type="checkbox" data-r="marcha_sobe" ${c.regras.marcha_sobe ? "checked" : ""}> Subir marcha: motor acima de
            <input type="number" data-l="rpm_sobe" value="${c.limiares.rpm_sobe}" style="width:80px"> rpm</label>
          <label style="display:block"><input type="checkbox" data-r="marcha_desce" ${c.regras.marcha_desce ? "checked" : ""}> Reduzir marcha: motor abaixo de
            <input type="number" data-l="rpm_desce" value="${c.limiares.rpm_desce}" style="width:80px"> rpm</label>
          <div class="pequeno fraco" style="margin-top:6px">Limiares de teste, sem base em ensaio. Usam a temperatura da <b>pastilha</b>,
          a rotação e a marcha (OBD). Com dados simulados (?demo=1) as mensagens saem marcadas como simuladas.</div>
        </div>
      </div>
      <div class="cartao" style="margin-top:10px" id="sim">
        <div class="linha" style="justify-content:space-between"><b>Simulador de MPC — ${LAV.simMPC.p.nPontos} pontos de velocidade e frenagem</b>
          <span class="selo" style="background:var(--aviso)">não é o MPC</span></div>
        <div class="pequeno fraco" style="margin:4px 0">Perfil de velocidade pela curvatura do traçado ativo
          (<b id="sim-trac">${LAV.esc(LAV.armazem.ativo("tracado")?.nome || "nenhum")}</b>): limite de aceleração lateral, frenagem e aceleração.
          Um piloto simulado percorre a volta e cada ponto vira uma mensagem falada, passando pelas mesmas regras de segurança.</div>
        <div class="linha pequeno">
          ${[["vMax_kmh", "vel. máx.", "km/h", 10, 120, 5], ["aLat", "acel. lateral", "m/s²", 0.5, 8, 0.5], ["aFreio", "frenagem", "m/s²", 0.5, 8, 0.5],
             ["aAcel", "aceleração", "m/s²", 0.5, 5, 0.5], ["avisoFreio_m", "avisar freio a", "m", 20, 200, 10]].map(([k, r, u, mi, ma, pa]) =>
            `<label>${r} <input type="number" data-sp="${k}" value="${LAV.simMPC.p[k]}" min="${mi}" max="${ma}" step="${pa}" style="width:70px"> ${u}</label>`).join("")}
          <label title="Acelerado: as mensagens ficam N vezes mais próximas no relógio real e o intervalo mínimo suprime mais. Para avaliar a voz, use ×1.">tempo <select data-sp="fator">${[1, 2, 4, 8].map((f) => `<option value="${f}" ${LAV.simMPC.p.fator === f ? "selected" : ""}>×${f}</option>`).join("")}</select></label>
        </div>
        <div class="linha" style="margin:8px 0"><button class="primario" id="sim-ini">${LAV.simMPC.rodando() ? "Parar" : "Iniciar volta simulada"}</button>
          <span class="pequeno" id="sim-st"></span></div>
        <canvas id="sim-graf" style="width:100%;height:220px;display:block"></canvas>
        <div style="max-height:34vh;overflow:auto;margin-top:6px" id="sim-tab"></div>
      </div>
      <div class="linha" style="justify-content:space-between;margin-top:6px"><h2>Registro</h2><button id="exp">Exportar CSV</button></div>
      <div class="cartao" style="overflow:auto;max-height:40vh" id="tabela"></div>`;
    const $ = (q) => el.querySelector(q);
    if ($("#vozfr")) $("#vozfr").onchange = (e) => { O.trocarVoz(e.target.value); };
    // indice ainda nao carregado: busca UMA vez e redesenha quando chegar (sem laco se faltar o arquivo)
    if (!ind && !tentouIndice) { tentouIndice = true; O.carregarIndice().then((i) => i && el && montar(el)); }
    $("#liga").onclick = () => { c.ativo ? O.desativar() : O.ativar(); montar(el); };
    $("#t1").onclick = () => { if (!c.ativo) O.ativar(); O.testar(1); montar(el); };
    $("#t2").onclick = () => { if (!c.ativo) O.ativar(); O.testar(2); montar(el); };
    el.querySelectorAll("[data-k]").forEach((x) => (x.onchange = () => { c[x.dataset.k] = x.checked; O.salvar(); }));
    el.querySelectorAll("[data-n]").forEach((x) => (x.onchange = () => { c[x.dataset.n] = +x.value; O.salvar(); }));
    el.querySelectorAll("[data-r]").forEach((x) => (x.onchange = () => { c.regras[x.dataset.r] = x.checked; O.salvar(); }));
    el.querySelectorAll("[data-l]").forEach((x) => (x.onchange = () => { c.limiares[x.dataset.l] = +x.value; O.salvar(); }));
    // ---- simulador de MPC ----
    el.querySelectorAll("[data-sp]").forEach((x) => (x.onchange = () => { LAV.simMPC.p[x.dataset.sp] = +x.value; LAV.simMPC.salvar(); calcularSim(); }));
    $("#sim-ini").onclick = () => {
      if (LAV.simMPC.rodando()) { LAV.simMPC.parar(); }
      else {
        if (!c.ativo) O.ativar(); // precisa do clique para liberar o som
        try { LAV.simMPC.iniciar(LAV.armazem.ativo("tracado")); } catch (err) { $("#sim-st").textContent = err.message; return; }
      }
      $("#sim-ini").textContent = LAV.simMPC.rodando() ? "Parar" : "Iniciar volta simulada";
    };
    plotSim?.destruir?.();
    plotSim = new LAV.Plot($("#sim-graf"), { eixoX: true });
    calcularSim();
    $("#exp").onclick = () => LAV.baixar(`orientacao_${new Date().toISOString().slice(0, 19).replace(/:/g, "-")}.csv`, O.csv(), "text/csv");
    // botoes de avaliacao (delegacao: a tabela e redesenhada)
    // pointerdown (e nao click): registra a nota no inicio do toque, antes de qualquer redesenho
    el.addEventListener("pointerdown", (e) => {
      const b = e.target.closest("[data-av]");
      if (!b) return;
      const item = O.registro.find((x) => String(x.t) === b.dataset.t);
      if (item) O.avaliar(item, b.dataset.av);
      desenhar(true);
    });
    assinatura = ""; desenhar(true);
  }

  function calcularSim() {
    if (!LAV.simMPC.rodando()) { try { LAV.simMPC.calcularPerfil(LAV.armazem.ativo("tracado")); } catch (e) { el.querySelector("#sim-st").textContent = e.message; } }
    desenharSim(true);
  }
  let tSim = 0;
  function desenharSim(forcar) {
    const P = LAV.simMPC.perfil(), E = LAV.simMPC.estado();
    if (!el || !P || (!forcar && performance.now() - tSim < 300)) return;
    tSim = performance.now();
    const series = [
      { nome: "limite da curva", cor: "#90a4ae", xs: Float64Array.from(P.s), ys: Float64Array.from(P.vCurva, (v) => v * 3.6), eixo: "km/h", unidade: "km/h", fraca: true },
      { nome: "perfil (alvo)", cor: "#ffeb3b", xs: Float64Array.from(P.s), ys: Float64Array.from(P.v, (v) => v * 3.6), eixo: "km/h", unidade: "km/h", casas: 0 },
    ];
    if (E?.rastroS.length > 1) series.push({ nome: "piloto simulado", cor: "#69f0ae", xs: Float64Array.from(E.rastroS), ys: Float64Array.from(E.rastroV), eixo: "km/h", unidade: "km/h", casas: 0 });
    plotSim.definir({ series, eixoX: { tipo: "distancia" } }, true);
    if (E) plotSim.definirCursor(E.s, false);
    plotSim.desenhar();
    const cor = { falada: "#69f0ae", adiada: "#ffeb3b", suprimida: "#90a4ae", descartada: "#ef5350", pendente: "transparent" };
    const freios = P.pontos.filter((q) => q.msg.acao === "frear_em").length;
    el.querySelector("#sim-st").textContent = E ? `${E.fim ? "volta concluída" : "rodando"} · ${E.s.toFixed(0)} / ${P.L.toFixed(0)} m · ${(E.v * 3.6).toFixed(0)} km/h · ${E.t.toFixed(0)} s`
      : `${P.L.toFixed(0)} m · ${P.zonas.length} zonas de frenagem · ${freios} avisos de freio entre os ${P.pontos.length} pontos`;
    if (LAV.simMPC.p.fator > 1) el.querySelector("#sim-st").textContent += ` · tempo ×${LAV.simMPC.p.fator}: mais supressões pelo intervalo (use ×1 para avaliar a voz)`;
    el.querySelector("#sim-tab").innerHTML = `<table><thead><tr><th class="num">#</th><th class="num">posição</th><th class="num">raio</th><th class="num">alvo</th><th>mensagem</th><th>status</th><th>motivo</th></tr></thead><tbody>
      ${P.pontos.map((q) => { const c = O.compor(q.msg); return `<tr${E && E.prox === q.n - 1 ? ' style="background:rgba(255,87,34,.12)"' : ""}>
        <td class="num">${q.n}</td><td class="num">${q.s.toFixed(0)} m</td><td class="num">${Number.isFinite(q.raio) && q.raio < 999 ? q.raio.toFixed(0) + " m" : "reta"}</td>
        <td class="num">${q.vAlvo.toFixed(0)} km/h</td><td>${LAV.esc(c.texto)}</td>
        <td>${q.status === "pendente" ? '<span class="fraco pequeno">—</span>' : `<span class="selo" style="background:${cor[q.status]}">${q.status}</span>`}</td>
        <td class="pequeno">${LAV.esc(q.motivo || "")}</td></tr>`; }).join("")}</tbody></table>`;
  }

  function num(k, rotulo, un, min, max, passo) {
    return `<label class="pequeno" style="display:flex;justify-content:space-between;gap:8px;margin-top:4px">${rotulo}
      <span><input type="number" data-n="${k}" value="${O.cfg[k]}" min="${min}" max="${max}" step="${passo}" style="width:80px"> ${un}</span></label>`;
  }

  const cor = { falada: "#69f0ae", adiada: "#ffeb3b", suprimida: "#90a4ae", descartada: "#ef5350" };
  // so redesenha quando o registro muda (redesenhar sempre trocava os botoes no meio do clique)
  function desenhar(forcar = false) {
    if (!el) return;
    const ass = O.registro.length + "|" + O.registro.slice(0, 30).map((x) => `${x.status}${x.avaliacao || ""}${x.seguiu ? x.seguiu.ok : ""}`).join(",");
    if (!forcar && ass === assinatura) return;
    assinatura = ass;
    const ult = O.registro.find((r) => r.status === "falada");
    const aU = ult ? `${ult.t}|${ult.avaliacao}|${ult.seguiu?.ok}` : "";
    if (forcar || aU !== assUltima) { assUltima = aU; el.querySelector("#ultima").innerHTML = ult
      ? `<div class="fraco pequeno">ÚLTIMA MENSAGEM FALADA · ${LAV.esc(ult.hora)}${ult.simulado ? ' <span class="selo-sim">SIM</span>' : ""}</div>
         <div style="font-size:24px;margin:6px 0">${LAV.esc(ult.texto)}</div>
         <div class="pequeno fraco">${LAV.esc(ult.origem)} · confiança ${(ult.confianca ?? 0).toFixed(2)} · ${ult.voz || ""}
           ${ult.seguiu ? ` · ${ult.seguiu.ok ? `piloto seguiu em ${ult.seguiu.s} s` : "piloto não seguiu no prazo"}` : ""}</div>
         <div class="linha" style="margin-top:8px">Esta mensagem
           <button data-av="ajudou" data-t="${ult.t}" class="${ult.avaliacao === "ajudou" ? "primario" : ""}">Ajudou</button>
           <button data-av="atrapalhou" data-t="${ult.t}" class="${ult.avaliacao === "atrapalhou" ? "primario" : ""}">Atrapalhou</button></div>`
      : '<div class="vazio">Nenhuma mensagem falada ainda.</div>'; }
    const r = O.registro;
    el.querySelector("#tabela").innerHTML = r.length ? `<table><thead><tr><th>hora</th><th>mensagem</th><th>status</th><th>motivo</th><th>origem</th><th class="num">conf.</th><th>seguiu</th><th>avaliação</th></tr></thead><tbody>
      ${r.slice(0, 200).map((x, i) => `<tr><td class="pequeno">${LAV.esc(x.hora)}</td><td>${LAV.esc(x.texto)}${x.simulado ? ' <span class="selo-sim">SIM</span>' : ""}</td>
        <td><span class="selo" style="background:${cor[x.status] || "#999"}">${x.status}</span></td><td class="pequeno">${LAV.esc(x.motivo)}</td>
        <td class="pequeno">${LAV.esc(x.origem)}</td><td class="num">${(x.confianca ?? 0).toFixed(2)}</td>
        <td class="pequeno">${x.seguiu ? (x.seguiu.ok ? `sim, ${x.seguiu.s} s` : "não") : x.esperado && x.status === "falada" ? "aguardando" : ""}</td>
        <td class="pequeno">${x.status === "falada" ? `<button data-av="ajudou" data-t="${x.t}" class="${x.avaliacao === "ajudou" ? "primario" : ""}">+</button><button data-av="atrapalhou" data-t="${x.t}" class="${x.avaliacao === "atrapalhou" ? "primario" : ""}">−</button>` : ""}</td></tr>`).join("")}
      </tbody></table>` : '<div class="vazio">Registro vazio. Ative o áudio e use os testes ou abra com ?demo=1.</div>';
  }

  return {
    titulo: "Orientação (áudio)", icone: "som", ordem: 3.7, montar,
    quadro() {
      if (!el) return;
      if (performance.now() - tTabela > 700) { tTabela = performance.now(); desenhar(); }
      if (LAV.simMPC.rodando() || LAV.simMPC.estado()?.fim) desenharSim(false);
      plotSim?.desenhar();
    },
    desmontar() { plotSim?.destruir?.(); plotSim = null; el = null; },
  };
})();
