// =====================================================================================
// DASHBOARD HIBRIDO — MODELO DE DADOS (sem visual). A tela desenha; isto guarda e valida.
//
// Layout = grade de COLUNAS x LINHAS com widgets retangulares que nao se sobrepoem:
//   { id, nome, colunas, linhas, widgets: [{ id, tipo, x, y, w, h, canais, janela_s, titulo }] }
//   tipo: "indicador" (ultimo valor de 1 canal), "grafico" (1-4 canais, ultimos janela_s s),
//         "mapa" (posicao e percurso GPS)
//   x, y: celula do canto superior esquerdo (0..colunas-1, 0..linhas-1); w, h em celulas.
// Layouts ficam no localStorage (LAV.prefs "dashboard.layouts"); o ativo em "dashboard.ativo".
// Ha layouts prontos (PRONTOS) que nao podem ser apagados, so copiados.
//
//   LAV.dashboard.validar(l) -> {ok, erros}   listar()   obter(id)   ativo()   definirAtivo(id)
//   salvar(l)   remover(id)   copiar(id, nome)   adicionar(l, w)   mover(l, wid, x, y, w?, h?)
//   tirar(l, wid)   lugarLivre(l, w, h)   exportar(id)   importar(json)
// =====================================================================================
"use strict";

LAV.dashboard = (() => {
  const TIPOS = {
    indicador: { min: 1, max: 1, w: 2, h: 1 },
    grafico: { min: 1, max: 4, w: 6, h: 2 },
    mapa: { min: 0, max: 0, w: 4, h: 3 },
  };
  const COLUNAS = 12, LINHAS = 6;

  const PRONTOS = [
    { id: "pista", nome: "Pista (mapa + velocidade)", colunas: COLUNAS, linhas: LINHAS, pronto: true, widgets: [
      { id: "w1", tipo: "mapa", x: 0, y: 0, w: 6, h: 6 },
      { id: "w2", tipo: "indicador", x: 6, y: 0, w: 3, h: 1, canais: ["veloc"] },
      { id: "w3", tipo: "indicador", x: 9, y: 0, w: 3, h: 1, canais: ["rpm_motor"] },
      { id: "w4", tipo: "grafico", x: 6, y: 1, w: 6, h: 3, canais: ["veloc", "veloc_hall"], janela_s: 60 },
      { id: "w5", tipo: "grafico", x: 6, y: 4, w: 6, h: 2, canais: ["acel_x", "acel_y"], janela_s: 30 },
    ] },
    { id: "motor", nome: "Motor", colunas: COLUNAS, linhas: LINHAS, pronto: true, widgets: [
      { id: "w1", tipo: "indicador", x: 0, y: 0, w: 3, h: 1, canais: ["rpm_motor"] },
      { id: "w2", tipo: "indicador", x: 3, y: 0, w: 3, h: 1, canais: ["acelerador"] },
      { id: "w3", tipo: "indicador", x: 6, y: 0, w: 3, h: 1, canais: ["temp_motor"] },
      { id: "w4", tipo: "indicador", x: 9, y: 0, w: 3, h: 1, canais: ["marcha"] },
      { id: "w5", tipo: "grafico", x: 0, y: 1, w: 12, h: 3, canais: ["rpm_motor", "acelerador"], janela_s: 60 },
      { id: "w6", tipo: "grafico", x: 0, y: 4, w: 12, h: 2, canais: ["map_kpa", "bico_largura_ms"], janela_s: 30 },
    ] },
  ];

  const ouvintes = [];
  const ler = () => LAV.prefs.ler("dashboard.layouts", []);
  const gravar = (ls) => LAV.prefs.salvar("dashboard.layouts", ls);
  const clonar = (o) => JSON.parse(JSON.stringify(o));
  function avisar() { ouvintes.forEach((f) => { try { f(); } catch (e) { console.error(e); } }); }

  const cobre = (a, b) => a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;

  function validar(l) {
    const erros = [];
    if (!l || typeof l !== "object") return { ok: false, erros: ["layout vazio"] };
    if (!l.id || !l.nome) erros.push("layout sem id ou nome");
    const C = l.colunas, L = l.linhas;
    if (!(Number.isInteger(C) && C > 0 && Number.isInteger(L) && L > 0)) erros.push("colunas/linhas inválidas");
    const ws = Array.isArray(l.widgets) ? l.widgets : (erros.push("widgets ausente"), []);
    const ids = new Set();
    ws.forEach((w, k) => {
      const nome = `widget ${w.id || k}`;
      const t = TIPOS[w.tipo];
      if (!w.id || ids.has(w.id)) erros.push(`${nome}: id vazio ou repetido`);
      ids.add(w.id);
      if (!t) { erros.push(`${nome}: tipo desconhecido "${w.tipo}"`); return; }
      if (![w.x, w.y, w.w, w.h].every(Number.isInteger) || w.w < 1 || w.h < 1 || w.x < 0 || w.y < 0
        || w.x + w.w > C || w.y + w.h > L) erros.push(`${nome}: fora da grade`);
      const n = (w.canais || []).length;
      if (n < t.min || n > t.max) erros.push(`${nome}: ${w.tipo} aceita ${t.min}–${t.max} canais (tem ${n})`);
      for (const c of w.canais || []) if (LAV.variavel && !LAV.variavel[c]) erros.push(`${nome}: canal desconhecido "${c}"`);
      if (w.tipo === "grafico" && w.janela_s !== undefined && !(w.janela_s > 0)) erros.push(`${nome}: janela_s > 0`);
    });
    for (let i = 0; i < ws.length; i++) for (let j = i + 1; j < ws.length; j++)
      if (TIPOS[ws[i].tipo] && TIPOS[ws[j].tipo] && cobre(ws[i], ws[j])) erros.push(`widgets ${ws[i].id} e ${ws[j].id} se sobrepõem`);
    return { ok: !erros.length, erros };
  }

  function listar() { return [...PRONTOS.map(clonar), ...ler()]; }
  function obter(id) { return listar().find((l) => l.id === id) || null; }

  function salvar(l) {
    if (PRONTOS.some((p) => p.id === l.id)) throw new Error("layout pronto não pode ser alterado; use copiar()");
    const v = validar(l);
    if (!v.ok) throw new Error(v.erros.join("; "));
    const ls = ler().filter((x) => x.id !== l.id);
    ls.push({ ...clonar(l), pronto: false });
    gravar(ls); avisar(); return l;
  }

  function novoId(prefixo, existentes) {
    let k = 1;
    while (existentes.has(`${prefixo}${k}`)) k++;
    return `${prefixo}${k}`;
  }

  function lugarLivre(l, w, h) {
    for (let y = 0; y + h <= l.linhas; y++)
      for (let x = 0; x + w <= l.colunas; x++)
        if (!l.widgets.some((o) => cobre({ x, y, w, h }, o))) return { x, y };
    return null;
  }

  // edicao em memoria: devolvem NOVO layout (nao gravam); a tela chama salvar() quando quiser
  function adicionar(l, w) {
    const t = TIPOS[w.tipo];
    if (!t) throw new Error(`tipo desconhecido: ${w.tipo}`);
    const n = clonar(l);
    const ww = w.w || t.w, hh = w.h || t.h;
    const pos = Number.isInteger(w.x) && Number.isInteger(w.y) ? { x: w.x, y: w.y } : lugarLivre(n, ww, hh);
    if (!pos) throw new Error("sem espaço livre na grade");
    const novo = { ...clonar(w), id: novoId("w", new Set(n.widgets.map((o) => o.id))), x: pos.x, y: pos.y, w: ww, h: hh };
    if (novo.tipo === "grafico" && novo.janela_s === undefined) novo.janela_s = 60;
    n.widgets.push(novo);
    const v = validar(n);
    if (!v.ok) throw new Error(v.erros.join("; "));
    return n;
  }

  function mover(l, wid, x, y, w, h) {
    const n = clonar(l);
    const alvo = n.widgets.find((o) => o.id === wid);
    if (!alvo) throw new Error(`widget ${wid} não existe`);
    Object.assign(alvo, { x, y }, w ? { w } : {}, h ? { h } : {});
    const v = validar(n);
    if (!v.ok) throw new Error(v.erros.join("; "));
    return n;
  }

  function tirar(l, wid) { const n = clonar(l); n.widgets = n.widgets.filter((o) => o.id !== wid); return n; }

  return {
    TIPOS, COLUNAS, LINHAS, PRONTOS, validar, listar, obter, salvar, lugarLivre, adicionar, mover, tirar,
    aoMudar: (f) => ouvintes.push(f),
    ativo() { return obter(LAV.prefs.ler("dashboard.ativo", "pista")) || clonar(PRONTOS[0]); },
    definirAtivo(id) { if (!obter(id)) throw new Error(`layout ${id} não existe`); LAV.prefs.salvar("dashboard.ativo", id); avisar(); },
    remover(id) {
      if (PRONTOS.some((p) => p.id === id)) throw new Error("layout pronto não pode ser apagado");
      gravar(ler().filter((x) => x.id !== id)); avisar();
    },
    copiar(id, nome) {
      const o = obter(id);
      if (!o) throw new Error(`layout ${id} não existe`);
      const n = { ...o, id: novoId("meu", new Set(listar().map((l) => l.id))), nome: nome || `${o.nome} (cópia)`, pronto: false };
      return salvar(n);
    },
    exportar(id) { const o = obter(id); return o ? JSON.stringify(o, null, 2) : null; },
    importar(json) {
      const l = typeof json === "string" ? JSON.parse(json) : json;
      if (PRONTOS.some((p) => p.id === l.id) || ler().some((x) => x.id === l.id)) l.id = novoId("meu", new Set(listar().map((x) => x.id)));
      return salvar(l);
    },
  };
})();
