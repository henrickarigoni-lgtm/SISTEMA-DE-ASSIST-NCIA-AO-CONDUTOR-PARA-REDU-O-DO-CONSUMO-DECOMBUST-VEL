// =====================================================================================
// CARACTERIZACAO: primeiro fluxo do app. Piloto -> Moto -> Sensores -> Tracado.
// Formularios GERADOS de LAV.SETUP. Cada valor guarda origem, fonte e confianca.
// =====================================================================================
"use strict";

LAV.telas.caracterizacao = (() => {
  const ABAS = [["piloto", "1. Piloto"], ["moto", "2. Moto"], ["sensores", "3. Sensores"], ["tracado", "4. Traçado"]];
  let mapa = null, editor = null, editando = null, cancelarSync = null;

  const completude = (tipo) => {
    const p = LAV.armazem.ativo(tipo);
    if (!p) return 0;
    const campos = LAV.camposSetup(tipo);
    return Math.round((100 * campos.filter((c) => preenchido(c, p.valores[c.id]?.valor)).length) / campos.length);
  };
  const preenchido = (c, v) => (c.tipo === "tabela" ? LAV.pontosTabela(v) >= 2 : v !== undefined && v !== "");
  const val = (tipo, id) => { const v = LAV.armazem.ativo(tipo)?.valores[id]?.valor; return v === undefined || v === "" ? null : Number(v); };

  function resumo() {
    const m = LAV.armazem.ativo("moto"), p = LAV.armazem.ativo("piloto");
    const mm = val("moto", "massa_moto"), mp = val("piloto", "massa"), me = val("piloto", "massa_equip");
    const total = mm !== null && mp !== null ? mm + mp + (me || 0) : null;
    return `<div class="cartao linha" style="justify-content:space-between;margin-bottom:12px">
      <div><div class="fraco pequeno">MOTO</div><b>${LAV.esc(m?.nome || "— nenhuma —")}</b></div>
      <div><div class="fraco pequeno">PILOTO</div><b>${LAV.esc(p?.nome || "— nenhum —")}</b></div>
      <div><div class="fraco pequeno">TRAÇADO</div><b>${LAV.esc(LAV.armazem.ativo("tracado")?.nome || "— nenhum —")}</b></div>
      <div><div class="fraco pequeno">MASSA TOTAL (moto + piloto + equip.)</div><b>${total === null ? "—" : total.toFixed(1) + " kg"}</b>
        ${total === null ? '<div class="fraco pequeno">falta massa da moto ou do piloto</div>' : ""}</div>
    </div>`;
  }

  function montar(el, sub) {
    if (mapa) { mapa.map.remove(); mapa = editor = null; } // troca de aba: libera o mapa anterior
    sub = ABAS.some(([a]) => a === sub) ? sub : "piloto";
    el.innerHTML = `<h1>Caracterização</h1>
      <p class="sub">Configure piloto, moto, sensores e traçado. Estes dados alimentam os modelos e o MPC.
      Valores de literatura ficam marcados como tal — nunca como medição do piloto.</p>
      ${resumo()}
      <div class="abas">${ABAS.map(([id, t]) => `<a href="#/caracterizacao/${id}" class="${id === sub ? "ativo" : ""}">${t}${id !== "tracado" ? `<span class="pct">${completude(id)}%</span>` : ""}</a>`).join("")}</div>
      <div id="corpo"></div>`;
    const corpo = el.querySelector("#corpo");
    if (sub === "tracado") tracado(corpo); else perfil(corpo, sub);
  }

  // ---------------- perfis (piloto / moto / sensores) ----------------
  function perfil(el, tipo) {
    const def = LAV.SETUP[tipo];
    const lista = LAV.armazem.lista(tipo);
    const p = LAV.armazem.ativo(tipo);
    el.innerHTML = `<div class="linha" style="margin-bottom:10px">
        <label>Perfil: <select id="sel">${lista.map((q) => `<option value="${q.id}" ${q.id === p?.id ? "selected" : ""}>${LAV.esc(q.nome)}</option>`).join("")}</select></label>
        <button id="novo">+ Novo</button>
        ${p ? '<button id="ren">Renomear</button><button id="dup">Duplicar</button><button id="del">Excluir</button>' : ""}
        ${lista.length > 1 ? '<button id="cmp">Comparar perfis</button>' : ""}
        ${p && LAV.camposSetup(tipo).some((c) => c.padrao) ? '<button id="padrao" title="Preenche só os campos vazios com valores de fonte conferida">Completar com dados de fabricante</button>' : ""}
        <span style="flex:1"></span>
        <button id="exp">Exportar JSON</button><label class="pequeno"><button id="impb">Importar JSON</button><input id="imp" type="file" accept=".json" hidden></label>
      </div><div id="form"></div>`;
    const $ = (s) => el.querySelector(s);
    $("#novo").onclick = () => { const n = prompt(`Nome do novo perfil de ${def.titulo.toLowerCase()}:`); if (n) { LAV.armazem.ativar(tipo, LAV.armazem.novo(tipo, n).id); LAV.app.recarregar(); } };
    $("#sel")?.addEventListener("change", (e) => { LAV.armazem.ativar(tipo, e.target.value); LAV.app.recarregar(); });
    if (p) {
      $("#ren").onclick = () => { const n = prompt("Novo nome:", p.nome); if (n) { p.nome = n; LAV.armazem.salvar(tipo, p); LAV.app.recarregar(); } };
      $("#dup").onclick = () => { LAV.armazem.ativar(tipo, LAV.armazem.duplicar(tipo, p.id).id); LAV.app.recarregar(); };
      $("#del").onclick = () => { if (confirm(`Excluir o perfil "${p.nome}"?`)) { LAV.armazem.remover(tipo, p.id); LAV.app.recarregar(); } };
    }
    if ($("#padrao")) $("#padrao").onclick = () => {
      let n = 0;
      for (const c of LAV.camposSetup(tipo)) if (c.padrao && (p.valores[c.id]?.valor === undefined || p.valores[c.id]?.valor === "")) { p.valores[c.id] = { ...c.padrao }; n++; }
      LAV.armazem.salvar(tipo, p); LAV.app.recarregar();
      setTimeout(() => alert(n ? `${n} campos preenchidos com dados de fabricante (marcados "a verificar").` : "Nenhum campo vazio com dado de fabricante disponível."), 50);
    };
    if ($("#cmp")) $("#cmp").onclick = () => comparar($("#form"), tipo);
    $("#exp").onclick = () => LAV.baixar(`lav_setup_${new Date().toISOString().slice(0, 10)}.json`, LAV.armazem.exportar());
    $("#impb").onclick = () => $("#imp").click();
    $("#imp").onchange = async (e) => {
      try { LAV.armazem.importar(await e.target.files[0].text()); LAV.app.recarregar(); } catch (err) { alert("Não consegui importar: " + err.message); }
    };
    if (!p) { $("#form").innerHTML = `<div class="vazio">Nenhum perfil de ${def.titulo.toLowerCase()}. Clique em <b>+ Novo</b>.</div>`; return; }
    formulario($("#form"), tipo, p);
  }

  function formulario(el, tipo, p) {
    const def = LAV.SETUP[tipo];
    const opts = (obj, sel) => `<option value="">—</option>` + Object.entries(obj).map(([k, r]) => `<option value="${k}" ${k === sel ? "selected" : ""}>${r}</option>`).join("");
    el.innerHTML = def.secoes.map((s) => `<h2>${s.titulo}</h2>
      <div class="param cab"><div>Parâmetro</div><div>Valor</div><div>Origem</div><div>Confiança</div><div>Fonte / referência</div></div>
      ${s.campos.map((c) => {
        const v = p.valores[c.id] || {};
        const entrada = c.tipo === "texto"
          ? `<input data-c="${c.id}" data-k="valor" value="${LAV.esc(v.valor ?? "")}">`
          : c.tipo === "opcoes"
          ? `<select data-c="${c.id}" data-k="valor"><option value="">—</option>${c.opcoes.map((o) => `<option ${o === v.valor ? "selected" : ""}>${o}</option>`).join("")}</select>`
          : c.tipo === "tabela"
          ? `<div class="pequeno" data-tabres="${c.id}"></div>`
          : `<input data-c="${c.id}" data-k="valor" type="number" step="any" value="${v.valor ?? ""}" placeholder="${c.faixa ? c.faixa.join(" a ") : ""}">`;
        return `<div class="param" data-campo="${c.id}">
          <div class="rot">${c.rotulo}${c.unidade ? ` <span class="fraco">(${c.unidade})</span>` : ""}
            ${c.dica ? `<small>${c.dica}</small>` : ""}
            ${c.refValor ? `<small>Literatura: ${c.refValor}</small>` : ""}
            ${c.info ? `<span class="info" data-info="${c.id}"></span>` : ""}
            <div class="fora" data-fora="${c.id}"></div></div>
          <div>${entrada}</div>
          <div><select data-c="${c.id}" data-k="origem">${opts(LAV.ORIGENS, v.origem)}</select></div>
          <div><select data-c="${c.id}" data-k="confianca">${opts(LAV.CONFIANCAS, v.confianca)}</select></div>
          <div><input data-c="${c.id}" data-k="fonte" value="${LAV.esc(v.fonte || "")}" placeholder="${c.ref ? "ref.: " + LAV.esc(c.ref.slice(0, 60)) + "…" : "de onde veio o valor"}" title="${LAV.esc(c.ref || "")}"></div>
          ${c.tipo === "tabela" ? `<div class="tab-campo tab-edit" data-tab="${c.id}"></div>` : ""}
        </div>`;
      }).join("")}`).join("") +
      `<h2>Notas</h2><textarea id="notas" rows="3" style="width:100%">${LAV.esc(p.notas || "")}</textarea>`;

    const campo = Object.fromEntries(LAV.camposSetup(tipo).map((c) => [c.id, c]));
    const checarFaixa = (id) => {
      const c = campo[id], v = p.valores[id]?.valor, alvo = el.querySelector(`[data-fora="${id}"]`);
      alvo.textContent = c.faixa && v !== "" && v !== undefined && (v < c.faixa[0] || v > c.faixa[1]) ? `fora da faixa plausível (${c.faixa.join(" a ")} ${c.unidade})` : "";
    };
    let timer;
    el.addEventListener("change", (e) => {
      const { c, k } = e.target.dataset;
      if (!c) return;
      const v = (p.valores[c] ||= {});
      v[k] = k === "valor" && e.target.type === "number" ? (e.target.value === "" ? "" : Number(e.target.value)) : e.target.value;
      // padroes razoaveis para nao deixar valor sem procedencia
      if (k === "valor" && v.valor !== "" && !v.origem) { v.origem = "informado"; el.querySelector(`[data-c="${c}"][data-k="origem"]`).value = "informado"; }
      if (k === "valor" && v.valor !== "" && !v.confianca) { v.confianca = "a_verificar"; el.querySelector(`[data-c="${c}"][data-k="confianca"]`).value = "a_verificar"; }
      if (k === "origem" && v.origem === "literatura" && !v.fonte && campo[c].ref) { v.fonte = campo[c].ref; el.querySelector(`[data-c="${c}"][data-k="fonte"]`).value = v.fonte; }
      checarFaixa(c);
      clearTimeout(timer); timer = setTimeout(() => LAV.armazem.salvar(tipo, p), 300);
    });
    el.querySelector("#notas").onchange = (e) => { p.notas = e.target.value; LAV.armazem.salvar(tipo, p); };
    Object.keys(campo).forEach(checarFaixa);
    atualizarInfo(el, campo, p);
    el.addEventListener("input", () => atualizarInfo(el, campo, p));
    for (const c of Object.values(campo)) if (c.tipo === "tabela") editorTabela(el.querySelector(`[data-tab="${c.id}"]`), c, p, () => {
      const v = (p.valores[c.id] ||= {});
      if (!v.origem) { v.origem = "informado"; el.querySelector(`[data-c="${c.id}"][data-k="origem"]`).value = "informado"; }
      if (!v.confianca) { v.confianca = "a_verificar"; el.querySelector(`[data-c="${c.id}"][data-k="confianca"]`).value = "a_verificar"; }
      clearTimeout(timer); timer = setTimeout(() => LAV.armazem.salvar(tipo, p), 300);
    });
  }

  // texto calculado sob o rotulo (ex.: raio nominal pela medida do pneu); le o que esta digitado agora
  function atualizarInfo(el, campo, p) {
    const valorDe = (id) => el.querySelector(`[data-c="${id}"][data-k="valor"]`)?.value ?? p.valores[id]?.valor;
    el.querySelectorAll("[data-info]").forEach((s) => { s.textContent = campo[s.dataset.info].info(valorDe) || ""; });
  }

  // editor de curva tabelada [[x, y], ...]: linhas editaveis, teste de interpolacao e mini grafico
  function editorTabela(box, c, p, aoMudar) {
    const [cx, cy] = c.colunas;
    const antigo = p.valores[c.id]?.valor;
    let tab = Array.isArray(antigo) ? antigo.map((r) => [...r]) : [];
    let xTeste = LAV.prefs.ler("tab.teste." + c.id, 13.5);
    const num = (s) => (s === "" ? "" : Number(s));
    const resumo = () => {
      const n = LAV.pontosTabela(tab);
      box.closest(".param").querySelector(`[data-tabres="${c.id}"]`).innerHTML = n >= 2 ? `<b>${n} pontos</b>` : `<span class="fraco">${n ? "1 ponto (mínimo 2)" : "vazia"}</span>`;
    };
    const gravar = () => { (p.valores[c.id] ||= {}).valor = tab.map((r) => [...r]); aoMudar(); resumo(); };
    const fora = (col, v) => v !== "" && (v < col.faixa[0] || v > col.faixa[1]);
    function desenhar() {
      const velho = !Array.isArray(antigo) && antigo !== undefined && antigo !== "" && !tab.length;
      box.innerHTML = `${velho ? `<div class="fora">Valor antigo de um número só (${LAV.esc(antigo)} ms): cadastre como um ponto da curva.</div>` : ""}
        <table><thead><tr><th>${cx.rotulo} (${cx.unidade})</th><th>${cy.rotulo} (${cy.unidade})</th><th></th></tr></thead><tbody>
        ${tab.map((r, i) => `<tr><td><input type="number" step="any" data-l="${i}" data-col="0" value="${r[0]}" placeholder="${cx.faixa.join(" a ")}"></td>
          <td><input type="number" step="any" data-l="${i}" data-col="1" value="${r[1]}" placeholder="${cy.faixa.join(" a ")}"></td>
          <td><button data-rem="${i}" title="Remover ponto">×</button><span class="fora" data-ff="${i}"></span></td></tr>`).join("")}
        </tbody></table>
        <div class="acoes"><button data-a="mais">+ Ponto</button>
          ${c.sugestaoX && !tab.length ? `<button data-a="sug">Linhas de ${c.sugestaoX[0]} a ${c.sugestaoX.at(-1)} ${cx.unidade}</button>` : ""}
          <span class="pequeno">Teste: em <input type="number" step="any" data-a="xt" value="${xTeste}" style="width:80px"> ${cx.unidade} → <b data-a="yt">—</b></span></div>
        <canvas></canvas>`;
      marcarFora(); teste(); grafico();
    }
    function marcarFora() {
      box.querySelectorAll("[data-ff]").forEach((s) => { const r = tab[s.dataset.ff]; s.textContent = fora(cx, r[0]) || fora(cy, r[1]) ? " fora da faixa" : ""; });
    }
    function teste() {
      const r = LAV.interpTabela(tab, xTeste), alvo = box.querySelector('[data-a="yt"]');
      if (alvo) alvo.textContent = r ? `${r.valor.toFixed(3)} ${cy.unidade}${r.fora ? " (fora dos pontos: usa a ponta)" : ""}` : "—";
    }
    function grafico() {
      const cv = box.querySelector("canvas"); if (!cv) return;
      const dpr = devicePixelRatio || 1, W = cv.clientWidth, H = cv.clientHeight;
      if (!W || !H) return;
      cv.width = W * dpr; cv.height = H * dpr;
      const g = cv.getContext("2d"); g.setTransform(dpr, 0, 0, dpr, 0, 0); g.clearRect(0, 0, W, H);
      g.font = "11px system-ui, sans-serif";
      const pts = tab.filter((r) => r[0] !== "" && r[1] !== "").map(([a, b]) => [+a, +b]).sort((a, b) => a[0] - b[0]);
      if (pts.length < 2) { g.fillStyle = LAV.tema.c("vazio"); g.textAlign = "center"; g.fillText("a curva aparece com 2 pontos ou mais", W / 2, H / 2); return; }
      const xs = pts.map((q) => q[0]), ys = pts.map((q) => q[1]);
      const x0 = Math.min(...xs), x1 = Math.max(...xs), y0 = Math.min(0, ...ys), y1 = Math.max(...ys) * 1.1 || 1;
      const E = 38, D = 8, T = 8, B = 18;
      const px = (x) => E + ((x - x0) / (x1 - x0 || 1)) * (W - E - D), py = (y) => T + (1 - (y - y0) / (y1 - y0 || 1)) * (H - T - B);
      g.strokeStyle = LAV.tema.c("grade"); g.beginPath(); g.moveTo(E, T); g.lineTo(E, H - B); g.lineTo(W - D, H - B); g.stroke();
      g.fillStyle = LAV.tema.c("texto");
      g.textAlign = "right"; g.fillText(y1.toFixed(2), E - 3, T + 8); g.fillText(y0.toFixed(2), E - 3, H - B);
      g.textAlign = "left"; g.fillText(`${x0} ${cx.unidade}`, E, H - 4); g.textAlign = "right"; g.fillText(`${x1} ${cx.unidade}`, W - D, H - 4);
      const cor = getComputedStyle(document.documentElement).getPropertyValue("--acento").trim();
      g.strokeStyle = g.fillStyle = cor; g.lineWidth = 2; g.beginPath();
      pts.forEach(([x, y], i) => (i ? g.lineTo(px(x), py(y)) : g.moveTo(px(x), py(y)))); g.stroke();
      pts.forEach(([x, y]) => { g.beginPath(); g.arc(px(x), py(y), 3.5, 0, 7); g.fill(); });
    }
    box.addEventListener("change", (e) => {
      e.stopPropagation(); // nao passa pelo listener geral do formulario
      const d = e.target.dataset;
      if (d.l !== undefined) { // so atualiza o resto: redesenhar a tabela tiraria o foco de quem esta passando de campo com Tab
        tab[+d.l][+d.col] = num(e.target.value); gravar(); marcarFora(); teste(); grafico();
      }
      else if (d.a === "xt") { xTeste = Number(e.target.value); LAV.prefs.salvar("tab.teste." + c.id, xTeste); teste(); }
    });
    box.addEventListener("click", (e) => {
      const d = e.target.dataset;
      if (d.rem !== undefined) { tab.splice(+d.rem, 1); gravar(); desenhar(); }
      else if (d.a === "mais") { tab.push(["", ""]); desenhar(); box.querySelector(`[data-l="${tab.length - 1}"][data-col="0"]`)?.focus(); }
      else if (d.a === "sug") { tab = c.sugestaoX.map((x) => [x, ""]); gravar(); desenhar(); }
    });
    resumo(); desenhar();
  }

  function comparar(el, tipo) {
    const lista = LAV.armazem.lista(tipo);
    const campos = LAV.camposSetup(tipo);
    el.innerHTML = `<div class="linha"><h2 style="margin:0">Comparação</h2><button id="volta">Voltar ao formulário</button></div>
      <div class="cartao" style="overflow:auto;margin-top:8px"><table><thead><tr><th>Parâmetro</th>${lista.map((p) => `<th class="num">${LAV.esc(p.nome)}</th>`).join("")}</tr></thead>
      <tbody>${campos.map((c) => {
        const vs = lista.map((p) => p.valores[c.id]);
        const dif = new Set(vs.map((v) => v?.valor ?? "")).size > 1;
        return `<tr${dif ? ' style="background:rgba(255,87,34,.08)"' : ""}><td>${c.rotulo} <span class="fraco">${c.unidade ? "(" + c.unidade + ")" : ""}</span></td>
          ${vs.map((v) => `<td class="num">${c.tipo === "tabela" ? (LAV.pontosTabela(v?.valor) ? LAV.pontosTabela(v.valor) + " pontos" : "—") : v?.valor ?? "—"}<div class="fraco pequeno">${v?.origem ? LAV.ORIGENS[v.origem] : ""}${v?.confianca ? " · " + LAV.CONFIANCAS[v.confianca] : ""}</div></td>`).join("")}</tr>`;
      }).join("")}</tbody></table></div><p class="fraco pequeno">Linhas destacadas: valores diferentes entre perfis.</p>`;
    el.querySelector("#volta").onclick = () => LAV.app.recarregar();
  }

  // ---------------- tracado: editor no mapa + a partir de ensaio ----------------
  function tracado(el) {
    cancelarSync?.(); cancelarSync = null;
    const lista = LAV.armazem.lista("tracado");
    const t = LAV.armazem.ativo("tracado");
    const comGPS = LAV.sessoes.lista.filter((s) => s.canais.lat && s.canais.long);
    el.innerHTML = `<div class="grade tracado-layout">
      <div>
        <div class="cartao">
          <b>Novo traçado no mapa</b>
          <div class="linha" style="margin-top:6px"><input id="busca" placeholder="Buscar endereço (ex.: UFSC Joinville)" style="flex:1"><button id="bbusca">Ir</button></div>
          <div style="margin-top:8px">
            <label><input type="radio" name="modo" value="ruas" checked> Seguir as ruas</label>
            <label style="margin-left:10px"><input type="radio" name="modo" value="livre"> Linha livre</label>
          </div>
          <ol class="pequeno fraco" style="padding-left:18px;margin:8px 0">
            <li>Clique no mapa: <b style="color:#69f0ae">A</b> é o início; cada clique acrescenta um ponto de passagem; o último é <b style="color:#ef5350">B</b>.</li>
            <li>Arraste um ponto para ajustar; botão direito remove.</li>
            <li>Para voltar ao início: <b>Fechar circuito</b>.</li>
          </ol>
          <div class="linha"><button id="desf">Desfazer</button><button id="fechar">Fechar circuito</button><button id="limpar">Limpar</button></div>
          <div id="rinfo" class="pequeno" style="margin-top:8px">0 pontos</div>
          <div id="raviso" class="pequeno" style="color:var(--aviso)"></div>
          <div class="linha" style="margin-top:8px"><input id="rnome" placeholder="Nome do traçado" style="flex:1"><button class="primario" id="rsalvar">Salvar</button></div>
          ${t?.waypoints ? '<button id="reditar" style="margin-top:6px">Editar o traçado selecionado</button>' : ""}
        </div>
        <details class="cartao" style="margin-top:10px"><summary><b>Criar a partir de um ensaio (GPS)</b></summary>
          <p class="fraco pequeno">Usa as posições GPS válidas do ensaio, um ponto a cada ~5 m. Ensaios abrem em <a href="#/ensaios">Ensaios e Dados</a>.</p>
          ${comGPS.length ? `<select id="ses" style="width:100%">${comGPS.map((s) => `<option value="${s.id}">${LAV.esc(s.nome)}</option>`).join("")}</select>
            <div class="linha" style="margin-top:8px"><button id="criar">Criar traçado do ensaio</button></div>`
          : '<div class="fraco pequeno">Nenhum ensaio com GPS aberto.</div>'}
        </details>
        <h2>Traçados salvos</h2>
        <div class="cartao">${lista.length ? lista.map((q) => `<label style="display:block;padding:3px 0"><input type="radio" name="tr" value="${q.id}" ${q.id === t?.id ? "checked" : ""}>
          ${LAV.esc(q.nome)} <span class="fraco pequeno">${(q.comprimento / 1000).toFixed(2)} km</span></label>`).join("") : '<span class="fraco">nenhum</span>'}</div>
        <div class="cartao" style="margin-top:8px"><b>Traçados entre dispositivos</b>
          <div id="tracados-sync" class="pequeno fraco" aria-live="polite" style="margin:6px 0"></div>
          <button id="sync-tracados">Sincronizar com a Raspberry</button></div>
        ${t ? `<div class="cartao" style="margin-top:10px">
          <div class="pequeno">Origem: ${LAV.esc(t.origem)}</div>
          ${t.gpsValido != null ? `<div class="pequeno">GPS válido no ensaio: ${t.gpsValido.toFixed(0)}% · ${t.saltos ?? 0} saltos descartados</div>` : ""}
          ${t.gpsFixes ? `<div class="pequeno" style="color:var(--aviso)">GPS: ${t.gpsFixes} posições novas (${t.gpsTaxaHz?.toFixed(1)} Hz); ${t.gpsPctRepetido?.toFixed(0)}% das linhas repetem a posição. Serve de referência visual, não de linha fina de pilotagem.</div>` : ""}
          <label class="pequeno" style="display:block;margin-top:8px">Posição da largada: <input id="larg" type="range" min="0" max="${t.pontos.length - 1}" value="${t.largada || 0}" style="width:100%"></label>
          <div class="linha" style="margin-top:8px"><button id="tren">Renomear</button><button id="tdel">Excluir</button><button id="texp">Exportar GeoJSON</button></div></div>` : ""}
        <div class="dica">Rota pelas ruas e fundo do mapa usam serviços públicos do OpenStreetMap e precisam de internet.
        Sem internet, use "Linha livre". O traçado salvo fica no app e funciona offline.</div>
      </div>
      <div id="mapa" class="mapa-grande"></div></div>`;
    const $ = (s) => el.querySelector(s);
    cancelarSync = LAV.armazem.aoMudarSync((s) => {
      const box = $("#tracados-sync"); if (!box) return;
      box.textContent = s.mensagem;
      box.style.color = s.estado === "ok" ? "#69f0ae" : s.estado === "offline" ? "#ffb74d" : "";
    });
    $("#sync-tracados").onclick = async () => {
      if (editor?.pontos.length) { $("#tracados-sync").textContent = "Salve ou limpe a rota em edição antes de atualizar."; return; }
      await LAV.armazem.sincronizar();
      LAV.app.recarregar();
    };
    mapa = new LAV.MapaReal($("#mapa"), { aviso: (m) => ($("#raviso").textContent = m) });
    const refs = (enq) => mapa.referencias({ trilhas: comGPS.map((s) => ({ nome: s.nome, cor: s.cor, lat: s.canais.lat, lon: s.canais.long })), tracado: LAV.armazem.ativo("tracado") }, enq);
    refs(true);
    editor = new LAV.EditorRota(mapa, { aoMudar: ({ pontos, distancia, fonte, aviso }) => {
      $("#rinfo").innerHTML = `${pontos} pontos · <b>${(distancia / 1000).toFixed(3)} km</b>${pontos >= 2 ? ` · ${fonte}` : ""}`;
      $("#raviso").textContent = aviso || "";
    } });
    el.querySelectorAll("input[name=modo]").forEach((r) => (r.onchange = () => editor.definirModo(r.value)));
    $("#desf").onclick = () => editor.desfazer();
    $("#fechar").onclick = () => editor.fecharCircuito();
    $("#limpar").onclick = () => editor.limpar();
    const buscar = async () => { try { $("#raviso").textContent = await mapa.buscar($("#busca").value); } catch (e) { $("#raviso").textContent = "Busca: " + e.message; } };
    $("#bbusca").onclick = buscar;
    $("#busca").onkeydown = (e) => { if (e.key === "Enter") buscar(); };
    $("#rsalvar").onclick = () => {
      const nome = $("#rnome").value.trim() || prompt("Nome do traçado:");
      if (!nome) return;
      const novo = editor.tracado(nome);
      if (!novo) { $("#raviso").textContent = "Marque pelo menos 2 pontos no mapa."; return; }
      if (editando) novo.id = editando;
      LAV.armazem.ativar("tracado", LAV.armazem.salvar("tracado", novo).id);
      editando = null;
      LAV.app.recarregar();
    };
    if ($("#reditar")) $("#reditar").onclick = () => {
      editando = t.id; $("#rnome").value = t.nome;
      el.querySelector(`input[name=modo][value=${t.modo || "livre"}]`).checked = true;
      editor.carregar(t);
    };
    // trocar de tracado redesenha a aba: nao perder sem aviso uma rota que esta sendo desenhada
    const descartar = () => !editor?.pontos.length || confirm("Há uma rota no mapa que não foi salva. Descartar?");
    el.querySelectorAll("input[name=tr]").forEach((r) => (r.onchange = () => {
      if (!descartar()) { const ant = el.querySelector(`input[name=tr][value="${t?.id}"]`); if (ant) ant.checked = true; return; }
      LAV.armazem.ativar("tracado", r.value); LAV.app.recarregar();
    }));
    if ($("#criar")) $("#criar").onclick = () => {
      const s = LAV.sessoes.obter($("#ses").value);
      const novo = criarTracado(s);
      if (!novo) return alert("Esse ensaio não tem posições GPS válidas suficientes.");
      const nome = prompt("Nome do traçado:", s.nome.replace(/\.csv$/i, ""));
      if (!nome) return;
      novo.nome = nome;
      LAV.armazem.ativar("tracado", LAV.armazem.salvar("tracado", novo).id);
      LAV.app.recarregar();
    };
    if (t) {
      $("#larg").oninput = (e) => { t.largada = +e.target.value; refs(false); };
      $("#larg").onchange = () => LAV.armazem.salvar("tracado", t);
      $("#tren").onclick = () => { const n = prompt("Novo nome:", t.nome); if (n) { t.nome = n; LAV.armazem.salvar("tracado", t); LAV.app.recarregar(); } };
      $("#tdel").onclick = () => { if (confirm(`Excluir "${t.nome}"?`)) { LAV.armazem.remover("tracado", t.id); LAV.app.recarregar(); } };
      $("#texp").onclick = () => LAV.baixar(`${t.nome}.geojson`, JSON.stringify({ type: "Feature", properties: { nome: t.nome, origem: t.origem, largada: t.largada || 0 },
        geometry: { type: "LineString", coordinates: t.pontos.map(([la, lo]) => [lo, la]) } }));
    }
  }

  // Tracado a partir do GPS de um ensaio. COMPRIMENTO = soma entre todas as posicoes novas
  // aceitas (mesmo calculo da distancia do ensaio). PONTOS = as mesmas posicoes reduzidas a uma
  // a cada >= 5 m, so para desenho/armazenamento (a reducao corta curvas: a soma dos pontos
  // reduzidos da menos que o comprimento; no "oito" 634,7 m x 646,1 m).
  function criarTracado(s) {
    const la = s.canais.lat, lo = s.canais.long;
    const g = LAV.sessoes.analisarGps(la, lo, s.t);
    if (g.idxFixes.length < 3) return null;
    const pontos = [];
    let ult = null;
    for (const i of g.idxFixes) {
      if (!ult || LAV.sessoes.haversine(ult[0], ult[1], la[i], lo[i]) >= 5) { pontos.push([la[i], lo[i]]); ult = [la[i], lo[i]]; }
    }
    const fim = g.idxFixes[g.idxFixes.length - 1];
    if (ult && (ult[0] !== la[fim] || ult[1] !== lo[fim])) pontos.push([la[fim], lo[fim]]);
    return { nome: "", pontos, largada: 0, comprimento: g.comprimento, origem: `ensaio "${s.nome}"`,
      gpsValido: (100 * g.validos) / la.length, saltos: g.saltos, gpsFixes: g.fixes, gpsTaxaHz: g.taxaFixHz, gpsPctRepetido: g.pctRepetido };
  }

  return {
    titulo: "Caracterização", icone: "ajustes", ordem: 1, montar,
    desmontar() { cancelarSync?.(); cancelarSync = null; mapa?.map.remove(); mapa = editor = null; },
  };
})();
