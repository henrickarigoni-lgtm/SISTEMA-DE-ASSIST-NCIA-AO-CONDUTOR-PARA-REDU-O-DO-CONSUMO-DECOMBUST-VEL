// =====================================================================================
// SESSOES: ensaios carregados na memoria (arquivo CSV, captura do ao vivo, simulado).
// Cada sessao tem tempo relativo (s), distancia (m) e a QUALIDADE medida de cada canal:
// taxa de amostragem, taxa real de atualizacao (valores repetidos nao contam), % sem dado
// e % fora da faixa plausivel. Os dados brutos nunca sao alterados.
// =====================================================================================
"use strict";

LAV.sessoes = (() => {
  const lista = [];
  const ouvintes = [];
  const avisar = () => ouvintes.forEach((f) => f());
  // lacuna a partir da qual o grafico nao liga duas amostras (10 x o intervalo tipico)
  const quebraDe = (t) => (LAV.Plot ? LAV.Plot.quebraDe(t) : Infinity);

  function qualidade(ys, t, id) {
    const n = ys.length;
    let validos = 0, mudancas = 0, fora = 0, ant = NaN;
    for (let i = 0; i < n; i++) {
      const v = ys[i];
      if (Number.isNaN(v)) continue;
      validos++;
      if (!LAV.naFaixa(id, v)) fora++;
      if (!Number.isNaN(ant) && v !== ant) mudancas++;
      ant = v;
    }
    const dur = n > 1 ? t[n - 1] - t[0] : 0;
    return {
      validos,
      pctNulo: n ? (100 * (n - validos)) / n : 100,
      pctFora: validos ? (100 * fora) / validos : 0,
      taxaAmostra: dur > 0 ? (n - 1) / dur : null,
      taxaAtualizacao: dur > 0 ? mudancas / dur : null,
      pctRepetido: validos > 1 ? 100 * (1 - mudancas / (validos - 1)) : null,
    };
  }

  const R = 6371000;
  function haversine(la1, lo1, la2, lo2) {
    const r = Math.PI / 180, dla = (la2 - la1) * r, dlo = (lo2 - lo1) * r;
    const a = Math.sin(dla / 2) ** 2 + Math.cos(la1 * r) * Math.cos(la2 * r) * Math.sin(dlo / 2) ** 2;
    return 2 * R * Math.asin(Math.sqrt(a));
  }

  // GPS: so conta POSICAO NOVA (fix). Os CSV gravam a ~100 Hz e o GPS atualiza a ~1-2 Hz:
  // ~98 % das linhas repetem a coordenada anterior e nao sao movimento.
  // Salto = velocidade entre DOIS FIXES consecutivos acima de vmax (padrao 80 m/s = 288 km/h).
  // (Antes o tempo era medido desde a ultima LINHA, ~0,01 s: a 40 km/h com GPS de 1 Hz o
  //  filtro rejeitava a mesma posicao em varias linhas seguidas ate aceita-la -> a distancia
  //  quase nao mudava, mas o contador mostrava ~767 "saltos" falsos em 1 min.)
  function analisarGps(lat, lon, t, vmax = 80) {
    const n = t.length, d = new Float64Array(n);
    let validos = 0, fixes = 0, saltos = 0, la = NaN, lo = NaN, tf = 0, fixAntLa = NaN, fixAntLo = NaN;
    const idxFixes = [];
    for (let i = 0; i < n; i++) {
      d[i] = i ? d[i - 1] : 0;
      if (!lat || Number.isNaN(lat[i]) || Number.isNaN(lon[i])) continue;
      validos++;
      if (lat[i] === fixAntLa && lon[i] === fixAntLo) continue; // repetida: nao e posicao nova
      fixAntLa = lat[i]; fixAntLo = lon[i];
      fixes++;
      if (!Number.isNaN(la)) {
        const passo = haversine(la, lo, lat[i], lon[i]);
        const dt = t[i] - tf;
        if (dt <= 0 || passo / dt > vmax) { saltos++; continue; }
        d[i] += passo;
      }
      la = lat[i]; lo = lon[i]; tf = t[i]; idxFixes.push(i);
    }
    const dur = n > 1 ? t[n - 1] - t[0] : 0;
    return { d, validos, fixes, saltos, idxFixes, comprimento: d[n - 1] || 0,
      taxaFixHz: dur > 0 ? fixes / dur : null, pctRepetido: validos ? 100 * (1 - fixes / validos) : null };
  }

  // distancia acumulada: GPS se houver posicoes validas suficientes; senao integra a velocidade
  function distancia(c, t) {
    const n = t.length, d = new Float64Array(n);
    const lat = c.lat, lon = c.long;
    const gpsOk = lat && lon && lat.filter((v) => !Number.isNaN(v)).length > n * 0.5;
    if (gpsOk) {
      const g = analisarGps(lat, lon, t);
      if (g.comprimento > 5) return { d: g.d, gps: g, fonte: `GPS (${g.fixes} posições novas, ${g.taxaFixHz?.toFixed(1)} Hz; ${g.saltos} saltos descartados)` };
    }
    for (const id of ["veloc", "veloc_hall"]) {
      const v = c[id];
      if (!v) continue;
      let soma = 0, ok = 0;
      for (let i = 1; i < n; i++) {
        const vi = v[i];
        if (!Number.isNaN(vi) && LAV.naFaixa(id, vi)) { soma += (vi / 3.6) * (t[i] - t[i - 1]); ok++; }
        d[i] = soma;
      }
      if (soma > 5 && ok > n * 0.5) return { d, fonte: `integral de ${LAV.variavel[id].rotulo}` };
    }
    return { d: null, fonte: "sem GPS nem velocidade válida" };
  }

  // monta a sessao a partir de { n, xs (ms desde 0h) ou null, colunas }
  function criar({ nome, origem, n, xs, colunas, conversoes = [], taxaPadrao = 10 }) {
    const t = new Float64Array(n);
    for (let i = 0; i < n; i++) t[i] = xs ? (xs[i] - xs[0]) / 1000 : i / taxaPadrao;
    const canais = {};
    const q = {};
    for (const [id, ys] of Object.entries(colunas)) {
      if (!LAV.variavel[id]) continue;
      const qq = qualidade(ys, t, id);
      if (qq.validos === 0) continue; // coluna toda vazia: canal ausente neste ensaio
      canais[id] = ys; q[id] = qq;
    }
    const dist = distancia(canais, t);
    const s = {
      id: novoId(), nome, origem, n, t,
      horaInicio: xs ? xs[0] : null, tempoReal: !!xs,
      dist: dist.d, distFonte: dist.fonte, gps: dist.gps || null,
      canais, qualidade: q, conversoes, formato: "lucas",
      duracao: n > 1 ? t[n - 1] : 0,
      quebraBase: quebraDe(t), quebra: {},
    };
    return s;
  }

  let serial = 0;
  const novoId = () => Date.now().toString(36) + (serial++).toString(36);
  const mesmoTempo = (a, b) => {
    if (a === b) return true;
    if (a.length !== b.length) return false;
    const passo = Math.max(1, Math.floor(a.length / 64));
    for (let i = 0; i < a.length; i += passo) if (a[i] !== b[i]) return false;
    return a[a.length - 1] === b[b.length - 1];
  };

  // Sessao de um REGISTRO do ESP32 (LAV.importar): cada canal com as suas amostras e o seu horario.
  // series = Map(canal -> { t: [s], v: [], barramento }). O canal com mais amostras vira a base
  // (s.t); os que tem exatamente o mesmo horario dividem a base; os outros ficam em s.tCanal.
  // O tempo comeca em 0 na primeira amostra do arquivo. Nenhum valor e alterado.
  function criarMulti({ nome, origem = "arquivo", formato = null, series, notas = [], quadros = [], cont = null }) {
    const prontos = [];
    const avisos = [...notas];
    let t0 = Infinity, t1 = -Infinity, foraOrdem = 0;
    for (const [id, sr] of series) {
      if (!LAV.variavel[id] || !sr.v.length) continue;
      let t = Float64Array.from(sr.t), v = Float64Array.from(sr.v);
      if (v.every((x) => Number.isNaN(x))) continue; // coluna toda vazia: canal ausente neste registro
      let fora = 0;
      for (let i = 1; i < t.length; i++) if (t[i] < t[i - 1]) fora++;
      if (fora) { // horario voltou dentro do canal: ordena por horario (estavel) para a busca funcionar
        const idx = Array.from(t.keys()).sort((a, b) => t[a] - t[b] || a - b);
        t = Float64Array.from(idx, (i) => sr.t[i]); v = Float64Array.from(idx, (i) => sr.v[i]); foraOrdem += fora;
      }
      if (t[0] < t0) t0 = t[0];
      if (t[t.length - 1] > t1) t1 = t[t.length - 1];
      prontos.push({ id, t, v, barramento: sr.barramento || "analog" });
    }
    if (!prontos.length) throw new Error("arquivo sem registros válidos");
    if (foraOrdem) avisos.push(`${foraOrdem} amostras estavam fora de ordem no horário e foram reposicionadas`);
    for (const p of prontos) for (let i = 0; i < p.t.length; i++) p.t[i] -= t0;
    const base = prontos.reduce((a, b) => (b.t.length > a.t.length ? b : a));
    const canais = {}, tCanal = {}, q = {}, quebra = {}, barramento = {}, mesmaBase = {};
    for (const p of prontos) {
      canais[p.id] = p.v; barramento[p.id] = p.barramento;
      q[p.id] = qualidade(p.v, p.t, p.id);
      quebra[p.id] = quebraDe(p.t);
      if (mesmoTempo(p.t, base.t)) mesmaBase[p.id] = p.v; else tCanal[p.id] = p.t;
    }
    const dist = distancia(mesmaBase, base.t);
    return {
      id: novoId(), nome, origem, formato, n: base.t.length, t: base.t, tCanal, barramento,
      horaInicio: null, tempoReal: true, tOrigem0: t0,
      dist: dist.d, distFonte: dist.d ? dist.fonte : "registro sem GPS", gps: dist.gps || null,
      canais, qualidade: q, conversoes: avisos, quadros, contagem: cont,
      duracao: t1 - t0, quebraBase: quebra[base.id], quebra,
    };
  }

  function adicionar(s) {
    // posicao livre mais baixa da paleta: quem ja esta aberto nao troca de cor
    const usadas = new Set(lista.map((x) => x.cor));
    let k = 0;
    while (usadas.has(k) && k < 8) k++;
    s.cor = k % 8;
    lista.push(s); avisar(); return s;
  }

  return {
    lista,
    obter: (id) => lista.find((s) => s.id === id),
    aoMudar: (f) => ouvintes.push(f),
    remover(id) { const i = lista.findIndex((s) => s.id === id); if (i >= 0) lista.splice(i, 1); avisar(); },
    // le um CSV de ensaio do rustfied (texto) e adiciona
    deCSV(nome, texto) {
      const c = LAV.csv.ler(texto);
      return adicionar(criar({ nome, origem: "arquivo", n: c.n, xs: c.xs, colunas: c.colunas, conversoes: c.conversoes }));
    },
    // abre QUALQUER registro conhecido: detecta o formato pelo cabecalho (LAV.importar)
    deArquivo(nome, texto) {
      const r = LAV.importar ? LAV.importar.ler(texto) : { formato: "lucas" };
      if (r.formato === "lucas") return this.deCSV(nome, texto);
      return adicionar(criarMulti({ nome, formato: r.formato, series: r.series, notas: r.notas, quadros: r.quadros, cont: r.cont }));
    },
    // fotografia do buffer ao vivo (ultimos ~5 min)
    doAoVivo(adicionarNaLista = true) {
      const ids = LAV.VARIAVEIS.map((v) => v.id);
      const j = LAV.dados.janela(ids);
      const s = criar({
        nome: `${LAV.conexao.DEMO ? "SIMULADO" : "Ao vivo"} ${new Date().toLocaleTimeString()}`,
        origem: LAV.conexao.DEMO ? "simulado" : "ao_vivo", n: j.xs.length, xs: j.xs, colunas: j.series,
      });
      return adicionarNaLista ? adicionar(s) : s;
    },
    // ao vivo COMPLETO: sensores do Pi + canais do ESP32, cada um com SEU horario
    // (s.tCanal[id]). Tempo em s desde a abertura do app. Ultimos ~5 min.
    doVivo() {
      const ids = LAV.VARIAVEIS.map((v) => v.id).filter((id) => LAV.vivo.ultimo(id));
      const series = {};
      for (const id of ids) { const s = LAV.vivo.serie(id, 300000); if (s.ys.length >= 2) series[id] = s; }
      // base = horario dos sensores do Pi (todos chegam juntos); senao o canal mais longo
      const idsPi = Object.keys(series).filter((id) => LAV.vivo.ultimo(id)?.fonte === "pi");
      const baseId = idsPi[0] || Object.keys(series).sort((a, b) => series[b].xs.length - series[a].xs.length)[0];
      const t = baseId ? series[baseId].xs : new Float64Array(0);
      const canais = {}, tCanal = {}, q = {}, mesmaBase = {}, quebra = {};
      for (const [id, s] of Object.entries(series)) {
        const igual = s.xs.length === t.length && s.xs[0] === t[0];
        canais[id] = s.ys; q[id] = qualidade(s.ys, s.xs, id);
        quebra[id] = Math.max(1, quebraDe(s.xs)); // ao vivo: mais de 1 s sem amostra e buraco
        if (!igual) tCanal[id] = s.xs; else mesmaBase[id] = s.ys;
      }
      const dist = distancia(mesmaBase, t);
      return {
        id: "aovivo", nome: LAV.conexao.DEMO ? "AO VIVO (simulado)" : "Ao vivo", origem: LAV.conexao.DEMO ? "simulado" : "ao_vivo",
        n: t.length, t, tCanal, horaInicio: null, tempoReal: true, dist: dist.d, distFonte: dist.fonte,
        canais, qualidade: q, conversoes: [], duracao: t.length > 1 ? t[t.length - 1] - t[0] : 0, cor: 1,
        quebraBase: Math.max(1, quebraDe(t)), quebra,
      };
    },
    criar, criarMulti, adicionar, qualidade, haversine, analisarGps,
  };
})();
