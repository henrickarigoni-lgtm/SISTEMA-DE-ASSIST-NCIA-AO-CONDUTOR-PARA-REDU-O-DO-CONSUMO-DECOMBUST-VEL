// =====================================================================================
// SIMULADOR DE FALHAS: estraga, de proposito, os quadros do REPLAY para testar como o app
// reage (telas, qualidade, voz). So atua em quadros injetados (LAV.replay); nunca toca nos
// dados reais do socket. Os quadros afetados levam {falha_simulada: [tipos]}.
//
// Cada falha: { tipo, inicio_s, duracao_s, canais?, valor?, atraso_ms? }, no relogio do replay
// (s desde o inicio da sessao). duracao_s = Infinity -> ate o fim.
//
//   perda_gps     apaga os canais de fonte "gps" (lat, long, veloc...)
//   lacuna_can    apaga os canais do ESP32 (fonte can/uds/bico/map) e descarta mensagens esp32
//   fora_faixa    troca o valor de `canais` por `valor` (padrao: 2x o limite superior da faixa)
//   atraso        segura o quadro inteiro por `atraso_ms` (chega atrasado, fora de ordem)
//   desconexao    descarta tudo (o app mostra "sem dados ha X s")
//   perda_sensor  apaga `canais` (sensor parou de responder)
//
//   LAV.falhas.definir([...])  LAV.falhas.lista()  LAV.falhas.limpar()
//   LAV.falhas.aplicar(m, t_s) -> [quadros]   LAV.falhas.liberar(t_s) -> [quadros atrasados]
//   LAV.falhas.CENARIOS  (prontos para o banco de testes)
// =====================================================================================
"use strict";

LAV.falhas = (() => {
  const TIPOS = {
    perda_gps: "Perda de GPS",
    lacuna_can: "Lacunas no CAN",
    fora_faixa: "Valor fora da faixa",
    atraso: "Atraso de entrega",
    desconexao: "Desconexão",
    perda_sensor: "Perda de sensor",
  };
  const FONTES_ESP32 = new Set(["can", "uds", "bico", "map"]);

  const CENARIOS = {
    tunel: { nome: "Túnel (GPS some 15 s)", falhas: [{ tipo: "perda_gps", inicio_s: 10, duracao_s: 15 }] },
    can_instavel: { nome: "CAN instável (3 lacunas de 2 s)", falhas: [10, 25, 40].map((t) => ({ tipo: "lacuna_can", inicio_s: t, duracao_s: 2 })) },
    sensor_doido: { nome: "Velocidade fora da faixa 5 s", falhas: [{ tipo: "fora_faixa", inicio_s: 10, duracao_s: 5, canais: ["veloc"] }] },
    rede_lenta: { nome: "Rede lenta (atraso 1,5 s por 20 s)", falhas: [{ tipo: "atraso", inicio_s: 10, duracao_s: 20, atraso_ms: 1500 }] },
    queda: { nome: "Queda da conexão 8 s", falhas: [{ tipo: "desconexao", inicio_s: 15, duracao_s: 8 }] },
    termopar_solto: { nome: "Termopar solto (até o fim)", falhas: [{ tipo: "perda_sensor", inicio_s: 10, duracao_s: Infinity, canais: ["termopar1"] }] },
  };

  let falhas = [];
  let fila = [];       // quadros atrasados: { ate, m }
  const contagem = {}; // tipo -> quadros afetados
  const ouvintes = [];

  function validar(f) {
    if (!TIPOS[f.tipo]) throw new Error(`tipo de falha desconhecido: ${f.tipo}`);
    if (!(f.inicio_s >= 0) || !(f.duracao_s > 0)) throw new Error(`${f.tipo}: inicio_s >= 0 e duracao_s > 0`);
    if ((f.tipo === "fora_faixa" || f.tipo === "perda_sensor") && !(f.canais && f.canais.length)) throw new Error(`${f.tipo}: informe canais`);
    if (f.tipo === "atraso" && !(f.atraso_ms > 0)) throw new Error("atraso: atraso_ms > 0");
    return { ...f, canais: f.canais ? [...f.canais] : undefined };
  }

  function idsDaFonte(m, teste) {
    return Object.keys(m).filter((k) => { const v = LAV.variavel?.[k]; return v && teste(v.fonte); });
  }

  function valorFora(id, f) {
    if (Number.isFinite(f.valor)) return f.valor;
    const fx = LAV.variavel?.[id]?.faixa;
    return fx ? fx[1] * 2 + 1 : 9999;
  }

  function marcar(m, tipo) { (m.falha_simulada ||= []).push(tipo); contagem[tipo] = (contagem[tipo] || 0) + 1; }

  function aplicar(m, t) {
    const ativas = falhas.filter((f) => t >= f.inicio_s && t < f.inicio_s + f.duracao_s);
    if (!ativas.length) return [m];
    let q = { ...m, simulado: true };
    if (q.amostras) q.amostras = { ...q.amostras };
    for (const f of ativas) {
      switch (f.tipo) {
        case "desconexao": marcar(q, f.tipo); return [];
        case "lacuna_can":
          if (q.barramento) { marcar(q, f.tipo); return []; }
          idsDaFonte(q, (fo) => FONTES_ESP32.has(fo)).forEach((k) => delete q[k]);
          marcar(q, f.tipo); break;
        case "perda_gps":
          (f.canais || idsDaFonte(q, (fo) => fo === "gps")).forEach((k) => { delete q[k]; if (q.amostras) delete q.amostras[k]; });
          marcar(q, f.tipo); break;
        case "perda_sensor":
          f.canais.forEach((k) => { delete q[k]; if (q.amostras) delete q.amostras[k]; });
          marcar(q, f.tipo); break;
        case "fora_faixa":
          f.canais.forEach((k) => { if (k in q) q[k] = valorFora(k, f); });
          marcar(q, f.tipo); break;
        case "atraso":
          marcar(q, f.tipo);
          fila.push({ ate: t + f.atraso_ms / 1000, m: q });
          return [];
      }
    }
    return [q];
  }

  function liberar(t) {
    if (!fila.length) return [];
    const prontos = fila.filter((x) => x.ate <= t).map((x) => x.m);
    fila = fila.filter((x) => x.ate > t);
    return prontos;
  }

  function avisar() { ouvintes.forEach((f) => { try { f(falhas); } catch (e) { console.error(e); } }); }

  return {
    TIPOS, CENARIOS, aplicar, liberar,
    definir(lista) { falhas = (lista || []).map(validar); fila = []; avisar(); return falhas; },
    cenario(id) { const c = CENARIOS[id]; if (!c) throw new Error(`cenario desconhecido: ${id}`); return this.definir(c.falhas); },
    adicionar(f) { falhas.push(validar(f)); avisar(); return falhas; },
    limpar() { falhas = []; fila = []; avisar(); },
    reiniciar() { fila = []; Object.keys(contagem).forEach((k) => delete contagem[k]); },
    lista: () => falhas.map((f) => ({ ...f })),
    contagem: () => ({ ...contagem }),
    pendentes: () => fila.length,
    aoMudar: (f) => ouvintes.push(f),
  };
})();
