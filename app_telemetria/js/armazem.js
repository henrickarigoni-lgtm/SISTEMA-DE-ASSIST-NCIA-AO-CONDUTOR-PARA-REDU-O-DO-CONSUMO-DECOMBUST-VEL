// =====================================================================================
// ARMAZEM: perfis de piloto/moto/sensores, tracados e configuracoes de analise.
// Perfis continuam locais; tracados personalizados tambem sincronizam com a API local do Pi.
// =====================================================================================
"use strict";

LAV.armazem = (() => {
  const CHAVE = "lav.setup.v1";
  const TIPOS = ["piloto", "moto", "sensores", "tracado", "analise"];
  let db = carregar();
  if (!Array.isArray(db.apagarTracado)) db.apagarTracado = [];
  const ouvintes = [];
  const ouvintesSync = new Set();
  let estadoSync = { estado: "aguardando", mensagem: "Aguardando sincronização com o Pi" };
  let promessaSync = null, filaSync = Promise.resolve(), pendentesSync = 0;

  function apiUrl(id) {
    if (!/^https?:$/.test(location.protocol)) return null;
    const u = new URL(location.href);
    u.port = "3002"; u.pathname = "/api/tracados"; u.search = ""; u.hash = "";
    return u.origin + u.pathname + (id ? `/${encodeURIComponent(id)}` : "");
  }
  const personalizado = (t) => t && typeof t.id === "string" && !t.id.startsWith("ref_");
  const dataMs = (t) => { const n = Date.parse(t?.atualizado || ""); return Number.isFinite(n) ? n : 0; };

  function estadoDeSync(estado, mensagem) {
    estadoSync = { estado, mensagem };
    ouvintesSync.forEach((f) => { try { f({ ...estadoSync }); } catch (e) { console.error(e); } });
  }
  function aoMudarSync(f) {
    ouvintesSync.add(f); f({ ...estadoSync });
    return () => ouvintesSync.delete(f);
  }

  async function pedirApi(url, metodo = "GET", corpo = null) {
    if (!url) throw new Error("app aberto sem endereço HTTP");
    const op = { method: metodo, cache: "no-store", credentials: "omit" };
    if (corpo !== null) { op.headers = { "Content-Type": "application/json" }; op.body = JSON.stringify(corpo); }
    const r = await fetch(url, op);
    if (!r.ok) throw new Error(`HTTP ${r.status}`);
    return r.status === 204 ? null : r.json();
  }

  function enviarTracado(metodo, item) {
    if (metodo !== "DELETE" && !personalizado(item)) return Promise.resolve();
    const id = metodo === "DELETE" ? item : item.id;
    const copia = metodo === "DELETE" ? null : JSON.parse(JSON.stringify(item));
    pendentesSync++;
    estadoDeSync("enviando", `Enviando alteração ao Pi (${pendentesSync} pendente(s))…`);
    const tarefa = filaSync.then(() => pedirApi(apiUrl(id), metodo, copia));
    filaSync = tarefa.then(() => {
      pendentesSync = Math.max(0, pendentesSync - 1);
      if (!pendentesSync) {
        estadoDeSync("ok", "Traçados sincronizados com o Pi");
      }
    }, (e) => {
      pendentesSync = Math.max(0, pendentesSync - 1);
      if (!pendentesSync) {
        estadoDeSync("offline", "Pi indisponível; a alteração ficou pendente neste navegador e será reenviada");
        setTimeout(() => sincronizar(), 15000);
      }
    });
    return filaSync;
  }

  async function sincronizar() {
    if (promessaSync) return promessaSync;
    promessaSync = (async () => {
      estadoDeSync("conectando", "Buscando traçados compartilhados no Pi…");
      const resposta = await pedirApi(apiUrl());
      if (!resposta || !Array.isArray(resposta.tracados)) throw new Error("resposta da API inválida");
      const remotos = new Map(resposta.tracados.filter(personalizado).map((t) => [t.id, t]));
      const excluidosRemotos = new Map((Array.isArray(resposta.excluidos) ? resposta.excluidos : [])
        .filter((t) => personalizado(t) && Number.isFinite(Date.parse(t.excluidoEm)))
        .map((t) => [t.id, t.excluidoEm]));
      const enviar = new Map(), excluir = new Set();
      let mudou = false;
      const localDe = (id) => db.tracado.find((t) => t.id === id) || null;
      const removerLocal = (id) => {
        if (db.tracado.some((t) => t.id === id)) { db.tracado = db.tracado.filter((t) => t.id !== id); mudou = true; }
      };
      const tombLocal = () => new Map(db.apagarTracado.filter((t) => t && personalizado(t) && Number.isFinite(Date.parse(t.excluidoEm))).map((t) => [t.id, t.excluidoEm]));
      const definirTomb = (id, data) => {
        const atual = tombLocal().get(id);
        if (!atual || Date.parse(data) > Date.parse(atual)) {
          db.apagarTracado = db.apagarTracado.filter((t) => t.id !== id);
          db.apagarTracado.push({ id, excluidoEm: data }); mudou = true;
        }
      };
      const limparTomb = (id) => {
        if (db.apagarTracado.some((t) => t.id === id)) { db.apagarTracado = db.apagarTracado.filter((t) => t.id !== id); mudou = true; }
      };

      for (const [id, data] of excluidosRemotos) {
        const local = localDe(id), tomb = tombLocal().get(id);
        if (local && dataMs(local) > Date.parse(data) && dataMs(local) > (Date.parse(tomb || "") || 0)) {
          limparTomb(id); enviar.set(id, local);
        } else {
          removerLocal(id); definirTomb(id, data);
        }
      }
      for (const [id, data] of tombLocal()) {
        const remoto = remotos.get(id);
        if (remoto && dataMs(remoto) > Date.parse(data)) limparTomb(id);
        else if (!excluidosRemotos.has(id) || Date.parse(data) > Date.parse(excluidosRemotos.get(id))) excluir.add(id);
      }
      for (const remoto of remotos.values()) {
        const tomb = tombLocal().get(remoto.id);
        if (tomb && Date.parse(tomb) >= dataMs(remoto)) { excluir.add(remoto.id); removerLocal(remoto.id); continue; }
        if (tomb) limparTomb(remoto.id);
        const i = db.tracado.findIndex((t) => t.id === remoto.id);
        const local = i >= 0 ? db.tracado[i] : null;
        if (!local || dataMs(remoto) > dataMs(local)) {
          if (i >= 0) db.tracado[i] = remoto; else db.tracado.push(remoto);
          mudou = true;
        } else {
          enviar.set(local.id, local);
        }
      }
      for (const local of db.tracado) if (personalizado(local) && !remotos.has(local.id) && !tombLocal().has(local.id)) enviar.set(local.id, local);
      for (const id of excluir) enviar.delete(id);
      if (mudou) gravar();
      if (excluir.size || enviar.size) {
        estadoDeSync("enviando", `Atualizando ${excluir.size + enviar.size} traçado(s) no Pi…`);
        for (const id of excluir) await pedirApi(apiUrl(id), "DELETE");
        for (const t of enviar.values()) await pedirApi(apiUrl(t.id), "PUT", t);
      }
      estadoDeSync("ok", `Sincronizado com o Pi · ${db.tracado.filter(personalizado).length} traçado(s)`);
      return { ok: true, total: db.tracado.filter(personalizado).length };
    })().catch((e) => {
      estadoDeSync("offline", "Não conectou ao Pi; os traçados continuam locais e serão reenviados");
      setTimeout(() => sincronizar(), 15000);
      return { ok: false, erro: e.message };
    }).finally(() => { promessaSync = null; });
    return promessaSync;
  }

  function vazio() {
    return { versao: 1, ...Object.fromEntries(TIPOS.map((t) => [t, []])), ativo: {} };
  }
  function carregar() {
    try {
      const s = localStorage.getItem(CHAVE);
      if (s) { const d = JSON.parse(s); return { ...vazio(), ...d }; }
    } catch { /* sem armazenamento: comeca vazio */ }
    return vazio();
  }
  function gravar() {
    try { localStorage.setItem(CHAVE, JSON.stringify(db)); } catch { /* segue so em memoria */ }
    ouvintes.forEach((f) => f());
  }
  const novoId = () => Date.now().toString(36) + Math.random().toString(36).slice(2, 6);

  // perfil novo ja com os valores padrao de fonte conferida
  function novoPerfil(tipo, nome) {
    const valores = {};
    if (LAV.SETUP[tipo]) for (const c of LAV.camposSetup(tipo)) if (c.padrao) valores[c.id] = { ...c.padrao };
    const p = { id: novoId(), nome, valores, notas: "", atualizado: new Date().toISOString() };
    db[tipo].push(p);
    if (!db.ativo[tipo]) db.ativo[tipo] = p.id;
    gravar();
    return p;
  }

  // Pre-cadastro: na primeira vez, ja cria a moto do projeto com os dados de fabricante conferidos
  // (entra uma vez, mesmo se o usuario ja tiver perfis proprios; nao troca o perfil ativo dele)
  db.refs ||= [];
  if (!db.refs.includes("ref_moto_g310gs_2022")) {
    novoPerfil("moto", "G 310 GS 2022 — dados de fabricante"); // so vira ativo se nao houver outro
    db.refs.push("ref_moto_g310gs_2022");
    gravar();
  }
  // Tracados de referencia (js/tracados_referencia.js) entram uma vez, se ainda nao existirem
  // (lembra quais ja entraram: se o usuario excluir, nao volta)
  for (const t of LAV.TRACADOS_REF || []) if (!db.refs.includes(t.id)) {
    if (!db.tracado.some((q) => q.id === t.id)) db.tracado.push(JSON.parse(JSON.stringify(t)));
    db.refs.push(t.id);
    db.ativo.tracado ||= t.id;
    gravar();
  }

  // Corrige uma vez o perfil ativo para a vazão estimada e a curva genérica de referência.
  // A vazão ainda precisa de bancada; a curva Bosch pertence a outro injetor e não é calibração.
  db.migracoes ||= {};
  const MIGRACAO_INJETOR = "inj-212_5-mlmin-bosch-ev6-20261121";
  if (!db.migracoes[MIGRACAO_INJETOR]) {
    const moto = db.moto.find((p) => p.id === db.ativo.moto) || db.moto[0];
    if (moto) {
      moto.valores ||= {};
      moto.valores.inj_vazao = {
        valor: 212.5, origem: "estimado", confianca: "nao_validado",
        fonte: "Estimativa registrada no projeto: 210–215 mL/min; ponto médio 212,5 mL/min. Sem ensaio de vazão e pressão diferencial confirmada.",
      };
      moto.valores.inj_tmorto = {
        valor: [[8, 1.77], [9, 1.31], [10, 1.10], [11, 0.93], [12, 0.77], [13, 0.66], [14, 0.57], [15, 0.47], [16, 0.37]],
        origem: "fabricante", confianca: "nao_validado",
        fonte: "Curva genérica Bosch EV6 0 280 156 086, 3 bar, 294 mL/min (catálogo Performance Bosch 2021/2022, p. 3). Comparador; não é o bico da BMW. https://www.boschaftermarket.com/xrm/media/images/country_specific/br/downloads_19/pdf_9/catlogo_performance_bosch_2021.pdf",
      };
      moto.atualizado = new Date().toISOString();
      db.migracoes[MIGRACAO_INJETOR] = moto.id;
      gravar();
    }
  }

  return {
    TIPOS,
    lista: (tipo) => db[tipo],
    obter: (tipo, id) => db[tipo].find((p) => p.id === id) || null,
    ativo: (tipo) => db[tipo].find((p) => p.id === db.ativo[tipo]) || db[tipo][0] || null,
    ativar(tipo, id) { db.ativo[tipo] = id; gravar(); },
    novo: novoPerfil,
    salvar(tipo, perfil) {
      perfil.atualizado = new Date().toISOString();
      const i = db[tipo].findIndex((p) => p.id === perfil.id);
      if (i >= 0) db[tipo][i] = perfil; else { perfil.id ||= novoId(); db[tipo].push(perfil); }
      if (tipo === "tracado" && Array.isArray(db.apagarTracado)) db.apagarTracado = db.apagarTracado.filter((t) => t.id !== perfil.id);
      gravar();
      if (tipo === "tracado") enviarTracado("PUT", perfil);
      return perfil;
    },
    duplicar(tipo, id) {
      const p = JSON.parse(JSON.stringify(this.obter(tipo, id)));
      p.id = novoId(); p.nome += " (cópia)";
      db[tipo].push(p); gravar(); if (tipo === "tracado") enviarTracado("PUT", p); return p;
    },
    remover(tipo, id) {
      db[tipo] = db[tipo].filter((p) => p.id !== id);
      if (db.ativo[tipo] === id) db.ativo[tipo] = db[tipo][0]?.id;
      const sincronizarExclusao = tipo === "tracado" && !String(id).startsWith("ref_");
      if (sincronizarExclusao) {
        db.apagarTracado = db.apagarTracado.filter((t) => t.id !== id);
        db.apagarTracado.push({ id, excluidoEm: new Date().toISOString() });
      }
      gravar();
      if (sincronizarExclusao) enviarTracado("DELETE", id);
    },
    aoMudar: (f) => ouvintes.push(f),
    aoMudarSync,
    estadoSync: () => ({ ...estadoSync }),
    sincronizar,
    // ---- arquivo JSON (para o MPC, backup e troca entre computadores) ----
    exportar() {
      return JSON.stringify({ ...db, exportado: new Date().toISOString(), app: "LAV Telemetria" }, null, 2);
    },
    importar(texto) {
      const d = JSON.parse(texto);
      if (d.versao !== 1) throw new Error("arquivo não é um setup LAV v1");
      // junta sem apagar: perfis com o mesmo id sao substituidos
      for (const t of TIPOS) for (const p of d[t] || []) {
        const i = db[t].findIndex((q) => q.id === p.id);
        if (i >= 0) db[t][i] = p; else db[t].push(p);
      }
      db.ativo = { ...db.ativo, ...(d.ativo || {}) };
      gravar();
      for (const t of d.tracado || []) if (personalizado(t) && dataMs(t) > (Date.parse(db.apagarTracado.find((q) => q.id === t.id)?.excluidoEm || "") || 0)) {
        db.apagarTracado = db.apagarTracado.filter((q) => q.id !== t.id);
        enviarTracado("PUT", t);
      }
    },
  };
})();

// Na primeira carga, traz traçados do Pi e publica os personalizados que só existiam neste navegador.
setTimeout(() => LAV.armazem.sincronizar(), 0);

// baixa um texto como arquivo (sem servidor)
LAV.baixar = (nome, texto, tipo = "application/json") => {
  const a = document.createElement("a");
  a.href = URL.createObjectURL(new Blob([texto], { type: tipo }));
  a.download = nome;
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 1000);
};
