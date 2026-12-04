// =====================================================================================
// SIMULADOR DE ENTRADAS (depuracao): monta o que o app receberia numa volta no tracado ativo
// (de fabrica: a rota de baixa velocidade em volta da UFSC Joinville, Lampert 2024, Fig. 28) e
// entrega como SESSAO, para tocar no Replay (Dashboard, Ao Vivo) ou abrir em Analises.
//
// O cenario tem duas partes, sempre identificadas (origem "simulado" + notas da sessao):
//
// 1. CINEMATICA NA ROTA (modelo). O perfil de velocidade e o do LAV.simMPC (ponto material:
//    limite de aceleracao lateral, de frenagem e de aceleracao) e o "piloto" segue o alvo com
//    atraso de reacao, como em LAV.simMPC. A cada 0,1 s (taxa do rustfied) saem:
//      lat, long        posicao sobre o tracado; o GPS repete a ultima posicao entre fixes
//                       (gpsHz, padrao 2 Hz: o modulo real mede ~1,9 Hz nos CSV do Lucas)
//      veloc, veloc_hall  velocidade (km/h), sem escorregamento
//      yaw              rumo (graus, 0 = norte, horario), entre -180 e 180
//      roll             inclinacao de curva coordenada: atan(v^2 * k / g), + para a direita
//      acel_x           longitudinal (m/s^2), + acelerando
//      acel_y, acel_z   NO REFERENCIAL DA MOTO (IMU presa a moto): em curva coordenada a lateral
//                       e 0 e a vertical vale raiz(g^2 + (v^2 k)^2)
//      vel_x, vel_y, vel_z  giros no referencial da moto (graus/s): taxa de inclinacao, e a taxa
//                       de guinada v*k decomposta pela inclinacao
//    Sem ruido, pista plana, sem transferencia de carga: e MODELO, nao medida. A orientacao real
//    da IMU na moto ainda nao foi caracterizada; a convencao acima e a do simulador.
//
// 2. REGISTRO REAL REPRODUZIDO (opcional). Os canais de um registro aberto (UDS, CAN, bico, MAP)
//    entram com as amostras e os horarios do arquivo. Registro mais curto que a volta recomeca do
//    inicio; mais longo e cortado no fim da volta. NAO ha relacao fisica entre o registro e a
//    cinematica: o registro exercita as telas com valores e taxas reais.
//
//   LAV.simulador.cinematica(tracado, {gpsHz}) -> { t, colunas, resumo }
//   LAV.simulador.cenario({ tracado, sessaoLog, gpsHz }) -> sessao (ja adicionada em LAV.sessoes)
// =====================================================================================
"use strict";

LAV.simulador = (() => {
  const G = 9.80665, DT = 0.1, GRAU = 180 / Math.PI;

  function cinematica(tracado, { gpsHz = 2 } = {}) {
    const perfil = LAV.simMPC.calcularPerfil(tracado, false); // valida o tracado e aplica os limites do Simulador de MPC
    const { DS, J, paraMetros, reamostrar, curvatura } = LAV.simMPC.geometria, P = LAV.simMPC.p;
    const xy = reamostrar(paraMetros(tracado.pontos)), n = xy.length;
    const [la0, lo0] = tracado.pontos[0], kr = (Math.PI / 180) * 6371000;
    // curvatura COM SINAL (+ = curva a direita) e rumo de cada ponto do tracado reamostrado
    const kS = xy.map((_, i) => {
      if (i < J || i >= n - J) return 0;
      const a = xy[i - J], b = xy[i], c = xy[i + J];
      const cruz = (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0]); // > 0 = vira a esquerda (x leste, y norte)
      return -Math.sign(cruz) * curvatura(a, b, c);
    });
    const kSuave = kS.map((_, i) => { let s = 0, c = 0; for (let j = i - 2; j <= i + 2; j++) if (j >= 0 && j < n) { s += kS[j]; c++; } return s / c; });
    const rumo = xy.map((_, i) => { const a = xy[Math.max(0, i - 1)], b = xy[Math.min(n - 1, i + 1)]; return Math.atan2(b[0] - a[0], b[1] - a[1]); });
    for (let i = 1; i < n; i++) { let d = rumo[i] - rumo[i - 1]; while (d > Math.PI) { rumo[i] -= 2 * Math.PI; d -= 2 * Math.PI; } while (d < -Math.PI) { rumo[i] += 2 * Math.PI; d += 2 * Math.PI; } }
    const xE = xy.map((p) => p[0]), yN = xy.map((p) => p[1]);
    const em = (v, s) => { const f = Math.max(0, Math.min(n - 1, s / DS)), i = Math.min(n - 2, Math.floor(f)), u = f - i; return v[i] + (v[i + 1] - v[i]) * u; };
    const alvoEm = (s) => perfil.v[Math.min(n - 1, Math.max(0, Math.round(s / DS)))];

    const cols = { lat: [], long: [], veloc: [], veloc_hall: [], yaw: [], roll: [], acel_x: [], acel_y: [], acel_z: [], vel_x: [], vel_y: [], vel_z: [] };
    const t = [];
    let s = 0, v = 15 / 3.6, tt = 0, rollAnt = null, latFix = NaN, lonFix = NaN, tFix = -Infinity;
    const passoGps = 1 / Math.max(0.1, gpsHz);
    const res = { vMax: 0, aLatMax: 0, rollMax: 0, aFrenMax: 0, aAcelMax: 0 };
    while (s < perfil.L && t.length < 200000) {
      const alvo = alvoEm(s + v * P.reacao_s);
      const a = Math.max(-P.aFreio * 1.2, Math.min(P.aAcel, (alvo - v) / 0.8));
      const vNovo = Math.max(1, v + a * DT), aReal = (vNovo - v) / DT;
      const k = em(kSuave, s), aLat = v * v * k, roll = Math.atan(aLat / G), guinada = v * k;
      const x = em(xE, s), y = em(yN, s);
      if (tt - tFix >= passoGps - 1e-9) { latFix = la0 + y / kr; lonFix = lo0 + x / (kr * Math.cos((la0 * Math.PI) / 180)); tFix = tt; }
      let yaw = (em(rumo, s) * GRAU) % 360; if (yaw > 180) yaw -= 360; if (yaw < -180) yaw += 360;
      t.push(tt * 1000);
      cols.lat.push(latFix); cols.long.push(lonFix);
      cols.veloc.push(v * 3.6); cols.veloc_hall.push(v * 3.6);
      cols.yaw.push(yaw); cols.roll.push(roll * GRAU);
      cols.acel_x.push(aReal); cols.acel_y.push(0); cols.acel_z.push(Math.hypot(G, aLat));
      cols.vel_x.push(rollAnt === null ? 0 : ((roll - rollAnt) / DT) * GRAU);
      cols.vel_y.push(guinada * Math.sin(roll) * GRAU); cols.vel_z.push(guinada * Math.cos(roll) * GRAU);
      rollAnt = roll;
      res.vMax = Math.max(res.vMax, v * 3.6); res.aLatMax = Math.max(res.aLatMax, Math.abs(aLat)); res.rollMax = Math.max(res.rollMax, Math.abs(roll * GRAU));
      res.aFrenMax = Math.max(res.aFrenMax, -aReal); res.aAcelMax = Math.max(res.aAcelMax, aReal);
      v = vNovo; s += v * DT; tt += DT;
    }
    const colunas = Object.fromEntries(Object.entries(cols).map(([id, a]) => [id, Float64Array.from(a)]));
    return { t: Float64Array.from(t), colunas, resumo: { ...res, duracao_s: tt, comprimento_m: perfil.L, amostras: t.length, gpsHz, limites: { vMax_kmh: P.vMax_kmh, aLat: P.aLat, aFreio: P.aFreio, aAcel: P.aAcel, reacao_s: P.reacao_s } } };
  }

  // canais de um registro, repetidos ate cobrir a duracao pedida (sequencia e valores do arquivo)
  function repetirRegistro(log, duracao) {
    const out = {}, dur = log.duracao || 0;
    let voltas = 0;
    for (const [id, ys] of Object.entries(log.canais)) {
      const tc = log.tCanal?.[id] || log.t;
      const passo = dur + (log.quebra?.[id] && Number.isFinite(log.quebra[id]) ? log.quebra[id] / 10 : 0.1); // recomeca um intervalo tipico depois do fim
      const t = [], v = [];
      for (let k = 0; k * passo < duracao && k < 10000; k++) {
        for (let i = 0; i < tc.length; i++) { const x = tc[i] + k * passo; if (x > duracao) break; t.push(x); v.push(ys[i]); }
        voltas = Math.max(voltas, k + 1);
        if (!(passo > 0)) break;
      }
      if (t.length) out[id] = { t: Float64Array.from(t), v: Float64Array.from(v), barramento: log.barramento?.[id] || "captura" };
    }
    return { canais: out, voltas };
  }

  function cenario({ tracado = LAV.armazem?.ativo("tracado"), sessaoLog = null, gpsHz = 2 } = {}) {
    if (!tracado) throw new Error("nenhum traçado ativo (cadastre em Mapa e Traçado)");
    const c = cinematica(tracado, { gpsHz });
    const R = c.resumo, n1 = (x, k = 1) => x.toFixed(k).replace(".", ",");
    const s = LAV.sessoes.criar({ nome: `SIM ${tracado.nome}${sessaoLog ? ` + ${sessaoLog.nome}` : ""}`, origem: "simulado", n: c.t.length, xs: c.t, colunas: c.colunas });
    s.horaInicio = null; s.formato = "simulador";
    s.conversoes = [
      `cinemática: MODELO de ponto material no traçado “${tracado.nome}” (${n1(R.comprimento_m, 0)} m em ${n1(R.duracao_s)} s; máx. ${n1(R.vMax)} km/h, lateral ${n1(R.aLatMax, 2)} m/s², inclinação ${n1(R.rollMax)}°); limites do Simulador de MPC: ${R.limites.vMax_kmh} km/h, lateral ${R.limites.aLat}, freio ${R.limites.aFreio}, aceleração ${R.limites.aAcel} m/s²`,
      `GPS repetindo a posição entre fixes a ${gpsHz} Hz; acelerações e giros no referencial da moto (curva coordenada); sem ruído`,
    ];
    if (sessaoLog) {
      const r = repetirRegistro(sessaoLog, R.duracao_s);
      s.tCanal = {}; s.barramento = {};
      for (const [id, x] of Object.entries(r.canais)) {
        if (s.canais[id]) continue; // a cinematica nao e sobrescrita por um canal de mesmo nome
        s.canais[id] = x.v; s.tCanal[id] = x.t; s.barramento[id] = x.barramento;
        s.qualidade[id] = LAV.sessoes.qualidade(x.v, x.t, id);
        s.quebra[id] = sessaoLog.quebra?.[id] ?? sessaoLog.quebraBase;
      }
      s.conversoes.push(`registro REAL reproduzido: “${sessaoLog.nome}” (${Object.keys(r.canais).length} canais, sequência e valores do arquivo${r.voltas > 1 ? `, repetido ${r.voltas}× para cobrir a volta` : ""}); sem relação física com a cinemática`);
    }
    s.simulacao = { tracado: tracado.id || tracado.nome, registro: sessaoLog ? sessaoLog.nome : null, resumo: R };
    return LAV.sessoes.adicionar(s);
  }

  return { cinematica, cenario, repetirRegistro };
})();
