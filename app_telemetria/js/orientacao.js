// =====================================================================================
// ORIENTACAO POR AUDIO (prototipo). Canal consultivo para o MPC falar com o piloto sem que ele
// precise olhar a tela. Hoje as recomendacoes vem de REGRAS DE TESTE (nao e o MPC); quando o
// MPC existir, ele manda { tipo: "mpc_recomendacao", ... } pelo backend e entra na mesma fila.
//
// Seguranca (toda recomendacao passa por aqui antes de tocar):
//   - so com dado VALIDO e RECENTE (idade <= idadeMax_s) e confianca >= confMin
//   - nao fala em curva (|roll| > inclMax) nem em frenagem forte: ADIA ate 5 s, depois descarta
//   - intervalo minimo entre mensagens (alerta de seguranca, prioridade 1, ignora o intervalo)
//   - mesma mensagem nao repete em 30 s
//   - tudo vai para o REGISTRO: falada / adiada / suprimida + motivo, origem, confianca,
//     se o piloto SEGUIU (ex.: marcha esperada em ate N s) e a AVALIACAO dele
//
// Som: bipe (WebAudio) e depois a FRASE: arquivo pronto de audio/frases/<voz>/<id>.wav (gerado
// pelo eSpeak/Piper ou gravado com a voz do usuario; funciona offline e igual no PC e no Pi).
// Frase sem arquivo cai na voz do navegador (speechSynthesis), se houver; senao fica so o bipe.
// =====================================================================================
"use strict";

LAV.orientacao = (() => {
  const PADRAO = {
    ativo: false, voz: true, bipes: true, volume: 0.8, vozFrases: "piper_cadu",
    intervaloMin_s: 8, repetirMin_s: 30, idadeMax_s: 2, confMin: 0.6,
    inclMax_graus: 20, desacelMax_ms2: 4, adiarMax_s: 5,
    regras: { freio: true, marcha_sobe: true, marcha_desce: true },
    limiares: { freio_c: 250, rpm_sobe: 7500, rpm_desce: 2200 },
  };
  const cfg = { ...PADRAO, ...LAV.prefs.ler("orientacao.cfg", {}) };
  cfg.regras = { ...PADRAO.regras, ...cfg.regras };
  cfg.limiares = { ...PADRAO.limiares, ...cfg.limiares };
  cfg.ativo = false; // o navegador so libera som depois de um clique: comeca sempre desligado

  const registro = [];
  const ouvintes = [];
  const pendentes = []; // adiadas (curva/frenagem)
  let ultimaFalada = -Infinity, ctxAudio = null;
  const ultimoPorId = {};

  // dependencias trocaveis nos testes
  const io = {
    agora: () => performance.now() / 1000,
    valor: (id) => LAV.vivo?.ultimo(id) ?? null,
    falar: (item) => falarItem(item),
    bipe: (prioridade) => bipar(prioridade),
  };

  const salvar = () => LAV.prefs.salvar("orientacao.cfg", { ...cfg, ativo: false });
  const avisar = () => ouvintes.forEach((f) => f());

  // ---------- som ----------
  function vozes() {
    try { return (window.speechSynthesis?.getVoices() || []).filter((v) => /^pt/i.test(v.lang)); } catch { return []; }
  }
  function vozDisponivel() {
    try { const pt = vozes(); if (pt.length) return pt[0].name; const todas = window.speechSynthesis?.getVoices() || []; return todas.length ? `${todas[0].name} (não é português)` : null; }
    catch { return null; }
  }
  function falarNavegador(texto) {
    if (!cfg.voz || !window.speechSynthesis) return false;
    const u = new SpeechSynthesisUtterance(texto);
    const pt = vozes()[0];
    if (pt) u.voice = pt;
    u.lang = "pt-BR"; u.rate = 1.1; u.volume = cfg.volume;
    window.speechSynthesis.cancel(); // a mais nova substitui a que estiver falando
    window.speechSynthesis.speak(u);
    return true;
  }
  // ---------- frases prontas (arquivos) ----------
  let indice = null;          // audio/frases/indice.json
  const buffers = {};         // "voz/frase" -> AudioBuffer (pre-carregado ao ativar)
  async function carregarIndice() {
    try { const r = await fetch("audio/frases/indice.json", { cache: "no-cache" }); indice = r.ok ? await r.json() : null; }
    catch { indice = null; }
    avisar();
    return indice;
  }
  // carrega um arquivo e marca onde comeca/termina o som (para emendar pedacos sem silencio)
  async function carregarUm(voz, f) {
    const k = `${voz}/${f}`;
    if (buffers[k]) return buffers[k];
    const r = await fetch(`audio/frases/${voz}/${f}.wav`);
    if (!r.ok) throw new Error(`HTTP ${r.status}`);
    const b = await ctxAudio.decodeAudioData(await r.arrayBuffer());
    const d = b.getChannelData(0), lim = 0.01;
    let i0 = 0, i1 = d.length - 1;
    while (i0 < i1 && Math.abs(d[i0]) < lim) i0++;
    while (i1 > i0 && Math.abs(d[i1]) < lim) i1--;
    b.ini = Math.max(0, i0 / b.sampleRate - 0.01); b.fim = Math.min(b.duration, i1 / b.sampleRate + 0.03);
    return (buffers[k] = b);
  }
  async function preCarregar() {
    if (!ctxAudio || !indice) return;
    const voz = vozEfetiva(), v = indice.vozes?.[voz];
    if (!v) return;
    await Promise.all(v.frases.map((f) => carregarUm(voz, f).catch(() => null)));
    avisar();
  }
  // voz escolhida; se ela nao existir neste computador, usa a melhor disponivel
  const PREFERENCIA = ["minha_voz", "piper_cadu", "piper_faber", "espeak_masc", "espeak_fem"];
  function vozEfetiva() {
    const v = indice?.vozes || {};
    if (v[cfg.vozFrases]) return cfg.vozFrases;
    return PREFERENCIA.find((k) => v[k]) || Object.keys(v)[0] || null;
  }
  const temArquivo = (frase) => { const v = vozEfetiva(); return !!(frase && v && indice.vozes[v].frases.includes(frase)); };
  // toca uma lista de arquivos emendados (frase inteira = lista de 1). false se faltar algum na memoria
  function tocarLista(ids, atraso) {
    const voz = vozEfetiva();
    const bs = ids.map((f) => buffers[`${voz}/${f}`]);
    if (!ctxAudio || bs.some((b) => !b)) return false;
    let t = ctxAudio.currentTime + atraso;
    for (const b of bs) {
      const src = ctxAudio.createBufferSource(), g = ctxAudio.createGain();
      g.gain.value = cfg.volume;
      src.buffer = b; src.connect(g).connect(ctxAudio.destination);
      const ini = ids.length > 1 ? b.ini ?? 0 : 0, dur = ids.length > 1 ? (b.fim ?? b.duration) - ini : b.duration;
      src.start(t, ini, dur);
      t += dur + (ids.length > 1 ? 0.04 : 0);
    }
    return true;
  }
  // devolve como a mensagem saiu: "arquivo (...)", "pedaços (...)", "voz do navegador" ou false (so bipe)
  function falarItem(item) {
    const n = item.prioridade === 1 ? 3 : item.prioridade === 2 ? 2 : 1;
    const atraso = cfg.bipes ? n * 0.16 + 0.05 : 0; // depois dos bipes
    const ids = item.pecas?.length ? item.pecas : item.frase ? [item.frase] : null;
    if (ids && ctxAudio && ids.every(temArquivo)) {
      const rot = `${item.pecas?.length ? "pedaços" : "arquivo"} (${indice.vozes[vozEfetiva()].rotulo})`;
      if (tocarLista(ids, atraso)) return rot;
      // ainda nao carregado (ex.: logo depois de ativar): carrega e toca; se falhar, usa a reserva
      const voz = vozEfetiva();
      Promise.all(ids.map((f) => carregarUm(voz, f))).then(() => tocarLista(ids, 0.05))
        .catch(() => { item.voz = falarNavegador(item.texto) ? "voz do navegador" : "só bipe"; avisar(); });
      return rot;
    }
    return falarNavegador(item.texto) ? "voz do navegador" : false;
  }

  // prioridade 1 = 3 bipes agudos; 2 = 2 medios; 3 = 1 grave
  function bipar(prioridade) {
    if (!cfg.bipes || !ctxAudio) return;
    const n = prioridade === 1 ? 3 : prioridade === 2 ? 2 : 1;
    const f = prioridade === 1 ? 1320 : prioridade === 2 ? 880 : 520;
    for (let k = 0; k < n; k++) {
      const t = ctxAudio.currentTime + k * 0.16;
      const o = ctxAudio.createOscillator(), g = ctxAudio.createGain();
      o.frequency.value = f; o.type = "square";
      g.gain.setValueAtTime(0.0001, t); g.gain.exponentialRampToValueAtTime(0.25 * cfg.volume, t + 0.01); g.gain.exponentialRampToValueAtTime(0.0001, t + 0.12);
      o.connect(g).connect(ctxAudio.destination); o.start(t); o.stop(t + 0.13);
    }
  }
  // precisa de um clique do usuario (politica de autoplay do navegador)
  function ativar() {
    try { ctxAudio ||= new (window.AudioContext || window.webkitAudioContext)(); ctxAudio.resume?.(); } catch { /* sem WebAudio */ }
    cfg.ativo = true; avisar();
    (indice ? Promise.resolve() : carregarIndice()).then(preCarregar);
  }
  function desativar() { cfg.ativo = false; window.speechSynthesis?.cancel(); avisar(); }

  // ---------- estado da conducao ----------
  function conducao() {
    const roll = io.valor("roll"), ax = io.valor("acel_x");
    const ocupado = [];
    if (roll && Math.abs(roll.v) > cfg.inclMax_graus && roll.idade_s <= cfg.idadeMax_s) ocupado.push(`em curva (inclinação ${Math.abs(roll.v).toFixed(0)}°)`);
    if (ax && -ax.v > cfg.desacelMax_ms2 && ax.idade_s <= cfg.idadeMax_s) ocupado.push(`frenagem forte (${(-ax.v).toFixed(1)} m/s²)`);
    return ocupado;
  }

  // ---------- fila ----------
  // r = { id, texto, prioridade (1 seguranca, 2 desempenho, 3 informacao), origem, confianca (0..1),
  //       simulado, dados: [ids usados], esperado: { canal, valor, prazo_s } }
  function recomendar(r) {
    const agora = io.agora();
    const item = { t: agora, hora: new Date().toLocaleTimeString("pt-BR"), ...r, status: "", motivo: "", seguiu: null, avaliacao: null };
    const motivo = bloqueio(item, agora);
    if (motivo === "adiar") { item.status = "adiada"; item.motivo = conducao().join(", "); pendentes.push(item); }
    else if (motivo) { item.status = "suprimida"; item.motivo = motivo; }
    else tocar(item, agora);
    registro.unshift(item);
    if (registro.length > 500) registro.pop();
    avisar();
    return item;
  }

  function bloqueio(item, agora) {
    if (!cfg.ativo) return "áudio desligado";
    if (item.teste) return ""; // botao de teste: toca na hora (e so para conferir o som)
    if ((item.confianca ?? 1) < cfg.confMin) return `confiança baixa (${(item.confianca ?? 0).toFixed(2)})`;
    for (const id of item.dados || []) {
      const u = io.valor(id);
      if (!u) return `sem dado de ${id}`;
      if (u.idade_s > cfg.idadeMax_s) return `dado velho (${id}, ${u.idade_s.toFixed(1)} s)`;
    }
    if (ultimoPorId[item.id] !== undefined && agora - ultimoPorId[item.id] < cfg.repetirMin_s) return "repetida (já falada há pouco)";
    if (item.prioridade !== 1 && agora - ultimaFalada < cfg.intervaloMin_s) return `intervalo mínimo (${cfg.intervaloMin_s} s)`;
    if (item.prioridade !== 1 && conducao().length) return "adiar";
    return "";
  }

  function tocar(item, agora) {
    item.status = "falada"; item.tFalada = agora;
    ultimaFalada = agora; ultimoPorId[item.id] = agora;
    io.bipe(item.prioridade);
    item.voz = io.falar(item) || "só bipe";
  }

  // ---------- ciclo (chamado a cada ~0,5 s) ----------
  function tick() {
    const agora = io.agora();
    // adiadas: tocam quando a conducao libera, ou somem depois de adiarMax_s
    for (let i = pendentes.length - 1; i >= 0; i--) {
      const p = pendentes[i];
      if (agora - p.t > cfg.adiarMax_s) { p.status = "descartada"; p.motivo = `condução ocupada por mais de ${cfg.adiarMax_s} s`; pendentes.splice(i, 1); continue; }
      if (!conducao().length) {
        const m = bloqueio({ ...p, prioridade: p.prioridade }, agora);
        if (!m) { p.motivo = `adiada ${(agora - p.t).toFixed(1)} s (${p.motivo})`; tocar(p, agora); pendentes.splice(i, 1); }
      }
    }
    // o piloto seguiu? (ex.: marcha esperada dentro do prazo)
    for (const r of registro) {
      if (r.status !== "falada" || !r.esperado || r.seguiu) continue;
      const u = io.valor(r.esperado.canal);
      const dt = agora - r.tFalada;
      if (u && u.v === r.esperado.valor) r.seguiu = { ok: true, s: +dt.toFixed(1) };
      else if (dt > r.esperado.prazo_s) r.seguiu = { ok: false, s: r.esperado.prazo_s };
    }
    if (cfg.ativo) regrasDeTeste();
    avisar();
  }

  // ---------- regras de TESTE (nao sao o MPC) ----------
  function regrasDeTeste() {
    const v = (id) => io.valor(id);
    const sim = (...ids) => ids.some((id) => v(id)?.simulado);
    const origem = "regra de teste (não é o MPC)";
    const freio = v("termopar1");
    if (cfg.regras.freio && freio && freio.v > cfg.limiares.freio_c)
      recomendarSeNova({ id: "freio_quente", frase: "freio_quente", texto: textoFrase("freio_quente", "Freio quente. Alivie as frenagens."), prioridade: 1, origem, confianca: 0.9, simulado: sim("termopar1"), dados: ["termopar1"] });
    const rpm = v("rpm_motor"), marcha = v("marcha");
    if (rpm && marcha) {
      const m = Math.round(marcha.v);
      if (cfg.regras.marcha_sobe && rpm.v > cfg.limiares.rpm_sobe && m >= 1 && m <= 5)
        recomendarSeNova({ id: `sobe_${m + 1}`, frase: `sobe_${m + 1}`, texto: textoFrase(`sobe_${m + 1}`, `Troque para a ${m + 1}ª.`), prioridade: 2, origem, confianca: 0.8, simulado: sim("rpm_motor", "marcha"), dados: ["rpm_motor", "marcha"], esperado: { canal: "marcha", valor: m + 1, prazo_s: 6 } });
      if (cfg.regras.marcha_desce && rpm.v < cfg.limiares.rpm_desce && m >= 2)
        recomendarSeNova({ id: `desce_${m - 1}`, frase: `desce_${m - 1}`, texto: textoFrase(`desce_${m - 1}`, `Reduza para a ${m - 1}ª.`), prioridade: 2, origem, confianca: 0.7, simulado: sim("rpm_motor", "marcha"), dados: ["rpm_motor", "marcha"], esperado: { canal: "marcha", valor: m - 1, prazo_s: 6 } });
    }
  }
  const textoFrase = (id, padrao) => indice?.frases?.[id] || padrao;
  // regras disparam a cada tick: so registra quando a condicao e "nova" (evita encher o registro)
  const ativasRegra = {};
  function recomendarSeNova(r) {
    const agora = io.agora();
    if (ativasRegra[r.id] && agora - ativasRegra[r.id] < cfg.repetirMin_s) return;
    ativasRegra[r.id] = agora;
    recomendar(r);
  }

  // ---------- tradutor: dado do MPC -> frase em portugues (texto + pedacos de audio) ----------
  const EXTENSO = ["zero", "um", "dois", "três", "quatro", "cinco", "seis", "sete", "oito", "nove", "dez", "onze", "doze", "treze",
    "quatorze", "quinze", "dezesseis", "dezessete", "dezoito", "dezenove"];
  const DEZENAS = { 20: "vinte", 30: "trinta", 40: "quarenta", 50: "cinquenta", 60: "sessenta", 70: "setenta", 80: "oitenta", 90: "noventa" };
  // inteiro 0..299 -> ids dos pedacos (ex.: 65 -> n60, e, n5; 120 -> cento, e, n20)
  function numeroPecas(n) {
    n = Math.round(n);
    if (n < 0 || n > 299) return null;
    if (n < 20) return [`n${n}`];
    if (n < 100) { const d = n - (n % 10), u = n % 10; return u ? [`n${d}`, "e", `n${u}`] : [`n${d}`]; }
    if (n === 100) return ["n100"];
    if (n < 200) return ["cento", "e", ...numeroPecas(n - 100)];
    if (n === 200) return ["n200"];
    return ["n200", "e", ...numeroPecas(n - 200)];
  }
  function numeroTexto(n) {
    n = Math.round(n);
    if (n < 20) return EXTENSO[n];
    if (n < 100) { const d = n - (n % 10), u = n % 10; return u ? `${DEZENAS[d]} e ${EXTENSO[u]}` : DEZENAS[d]; }
    if (n === 100) return "cem";
    if (n < 200) return `cento e ${numeroTexto(n - 100)}`;
    if (n === 200) return "duzentos";
    return `duzentos e ${numeroTexto(n - 200)}`;
  }
  const arred = (v, passo) => Math.round(v / passo) * passo;
  // msg do MPC: { acao, valor (km/h), distancia_m, prioridade, confianca, ... } -> { texto, pecas, id }
  // Arredonda para o piloto poder agir (velocidade de 5 em 5 km/h, distancia de 10 em 10 m).
  function compor(m) {
    const v = LAV.numero(m.valor), d = LAV.numero(m.distancia_m);
    switch (m.acao) {
      case "velocidade_alvo": { const k = arred(v, 5); return { id: `vel_${k}`, texto: `Velocidade ${numeroTexto(k)}.`, pecas: ["velocidade", ...numeroPecas(k)] }; }
      case "acelerar_ate": { const k = arred(v, 5); return { id: `acel_${k}`, texto: `Acelere até ${numeroTexto(k)}.`, pecas: ["acelere_ate", ...numeroPecas(k)] }; }
      case "reduzir_para": { const k = arred(v, 5); return { id: `red_${k}`, texto: `Reduza para ${numeroTexto(k)}.`, pecas: ["reduza_para", ...numeroPecas(k)] }; }
      case "frear_em": {
        const k = arred(d, 10);
        if (k < 15) return { id: "freie_agora", texto: "Freie agora.", pecas: ["freie_agora"] };
        return { id: `frear_${k}`, texto: `Freie em ${numeroTexto(k)} metros.`, pecas: ["freie_em", ...numeroPecas(k), "metros"] };
      }
      default: return m.frase ? { id: m.frase, texto: indice?.frases?.[m.frase] || String(m.texto || ""), pecas: [m.frase] }
        : { id: String(m.texto || "?"), texto: String(m.texto || ""), pecas: null }; // texto livre: so a voz do navegador
    }
  }
  // entrada unica para recomendacoes do MPC (backend) e do simulador de MPC
  function recomendarMPC(m, origem = "MPC") {
    const c = compor(m);
    if (c.pecas && temArquivo(c.id)) c.pecas = [c.id]; // frase inteira pronta (sem emendas) quando existe
    // aviso ligado a um LUGAR (ex.: freio da curva 3) nao e "repetido" so porque a mesma frase foi
    // dita para outra curva: a regra de repeticao passa a valer por frase + zona
    if (m.zona !== undefined && m.zona !== null) c.id = `${c.id}@zona${m.zona}`;
    return recomendar({ id: c.id, pecas: c.pecas, texto: c.texto, prioridade: m.prioridade || 2, origem, confianca: LAV.numero(m.confianca) ?? 0,
      simulado: !!m.simulado, dados: m.dados || [], esperado: m.esperado || null, acao: m.acao, ponto: m.ponto ?? null });
  }

  // recomendacao vinda do MPC (futuro), pelo backend
  if (LAV.conexao?.aoReceberBruto) LAV.conexao.aoReceberBruto((m) => {
    if (m?.tipo !== "mpc_recomendacao") return false;
    recomendarMPC(m);
    return true;
  });

  function avaliar(item, nota) { item.avaliacao = nota; avisar(); }
  function csv() {
    const q = (x) => `"${String(x ?? "").replace(/"/g, '""')}"`;
    return ["hora,texto,prioridade,origem,confianca,simulado,status,motivo,voz,seguiu,tempo_s,avaliacao",
      ...registro.slice().reverse().map((r) => [r.hora, r.texto, r.prioridade, r.origem, r.confianca, r.simulado ? "sim" : "nao", r.status, r.motivo, r.voz || "",
        r.seguiu ? (r.seguiu.ok ? "sim" : "nao") : "", r.seguiu?.s ?? "", r.avaliacao || ""].map(q).join(","))].join("\n");
  }

  let timer = null;
  return {
    cfg, registro, PADRAO, io,
    ativar, desativar, recomendar, tick, avaliar, csv, salvar, vozDisponivel, carregarIndice, preCarregar,
    indice: () => indice, temArquivo, vozEfetiva,
    compor, recomendarMPC, numeroPecas, numeroTexto,
    trocarVoz(v) { cfg.vozFrases = v; salvar(); preCarregar(); },
    aoMudar: (f) => ouvintes.push(f),
    // ?audio=1 (janela do icone, aberta com --autoplay-policy=no-user-gesture-required): ja liga o som
    iniciar() {
      if (!timer) timer = setInterval(tick, 500);
      carregarIndice().then(() => { if (new URLSearchParams(location.search).get("audio") === "1") ativar(); });
    },
    estadoAudio: () => ctxAudio?.state || "sem áudio",
    testar(prioridade) {
      const frase = prioridade === 1 ? "teste_alerta" : "teste_orientacao";
      return recomendar({ id: `teste_${Date.now()}`, frase, texto: textoFrase(frase, prioridade === 1 ? "Teste de alerta." : "Teste de orientação."), prioridade, origem: "botão de teste", confianca: 1, simulado: true, dados: [], teste: true });
    },
  };
})();
