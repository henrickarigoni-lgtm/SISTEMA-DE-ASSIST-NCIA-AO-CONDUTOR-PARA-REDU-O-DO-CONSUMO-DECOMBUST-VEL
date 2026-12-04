// =====================================================================================
// CAN DA G 310 GS: mapa dos barramentos, ECUs e enderecamento, tirado do codigo e dos
// relatorios do projeto (fonte de verdade: o firmware do ESP32 e os relatorios 007/008/015).
//
//   - isotp.h ............ enderecamento BMW Motorrad (ISO-TP estendido, byte de alvo)
//   - ids_dme.h + DBC/g310_bus2.dbc .. IDs de broadcast do barramento interno
//   - Relatorio_007 ...... sweep de DIDs (DME 0x64xx com dado, painel 26 DIDs)
//   - Relatorio_008 ...... 22 IDs do barramento interno, taxas, origem por remocao de no
//   - g310_sinais_equacoes.csv -> js/can_catalogo_dids.js (293 sinais UDS com escala)
// =====================================================================================
"use strict";

LAV.CAN = {
  barramentos: {
    obd: {
      nome: "CAN de diagnóstico (conector OBD)", kbps: 500,
      resumo: "Pede cada dado às centrais. Quanto mais dados marcados, mais lenta a atualização.",
      natureza: "Pergunta-resposta (UDS sobre ISO-TP estendido BMW). Em broadcast só circula o 0x130.",
      como: "O ESP32 pergunta (0x6F1) e a ECU responde (0x600 + endereço). Taxa limitada pela ECU: rtt ≈ 24,1 ms + 8,25 ms por quadro de continuação (Rel. 007).",
    },
    interno: {
      nome: "CAN interno de alta velocidade", kbps: 500,
      resumo: "Só escuta o que as centrais já transmitem.",
      natureza: "Broadcast puro: 22 IDs, ~827 quadros/s, ~18 % de carga. Sem perguntas: só escutar.",
      como: "O ESP32 escuta (modo LISTEN_ONLY) e o app decodifica os IDs conhecidos (DBC g310_bus2.dbc).",
    },
  },
  // Um ESP32 tem UM controlador TWAI: escuta UM barramento por vez. "Ambos" exige dois ESP32
  // (ou dois transceptores com troca), alinhados pelo 0x130, que circula nos dois (Rel. 007).
  ecus: {
    DME: { nome: "DME (injeção, Bosch ME17.2.4)", alvo: 0x12, req: 0x6F1, resp: 0x612 },
    ABS: { nome: "ABS", alvo: 0x29, req: 0x6F1, resp: 0x629 },
    KOMBI: { nome: "Painel (Kombi)", alvo: 0x60, req: 0x6F1, resp: 0x660 },
  },
  obd2: { funcional: 0x7DF, fisico: 0x7E0, resposta: 0x7E8, obs: "OBD-II padrão (ISO 15765-4), sem byte de alvo." },

  // Broadcast do barramento interno (Rel. 008). sinais: [nome, bitInicio, bits, fator, offset, unidade, canalApp]
  broadcast: [
    { id: 0x110, ecu: "DME", hz: 100, estado: "decodificado", sinais: [["Acelerador", 40, 8, 0.49505, -16.337, "%", "acelerador"]], obs: "Fonte principal do acelerador: 33 contagens solto, 235 no fim de curso." },
    { id: 0x10C, ecu: "DME", hz: 100, estado: "decodificado", sinais: [["Acelerador (eco)", 40, 8, 0.52632, -33.684, "%", null]], obs: "Cópia quase exata do 0x110 b5; b7 = derivado não linear." },
    { id: 0x190, ecu: "DME", hz: 100, estado: "parcial", sinais: [["Acelerador grosso", 28, 12, 1, 0, "", null]], obs: "Campo de 12 bits, 26 passos." },
    { id: 0x194, ecu: "DME", hz: 100, estado: "nao_aberto", sinais: [], obs: "Candidato a rotação/carga (precisa de log com motor ligado)." },
    { id: 0x293, ecu: "DME", hz: 100, estado: "nao_aberto", sinais: [], obs: "Candidato a rotação/carga." },
    { id: 0x130, ecu: "DME", hz: 10, estado: "nao_aberto", sinais: [], obs: "Circula NOS DOIS barramentos: régua para alinhar capturas." },
    ...[0x2AC, 0x2B2, 0x2B4, 0x2BC, 0x2BE, 0x2F8].map((id) => ({ id, ecu: "DME", hz: 10, estado: "nao_aberto", sinais: [], obs: "10 Hz: candidato a temperatura, marcha ou nível." })),
    { id: 0x380, ecu: "DME", hz: 1, estado: "parcial", sinais: [], obs: "Carrega parte do VIN em ASCII." },
    ...[0x3F8, 0x3FA, 0x410].map((id) => ({ id, ecu: "DME", hz: 1, estado: "nao_aberto", sinais: [], obs: "1 Hz: identificação/diagnóstico." })),
    ...[[0x120, 100], [0x290, 100], [0x2A0, 20], [0x2A2, 10], [0x2B0, 10], [0x3FF, 10]].map(([id, hz]) => ({ id, ecu: "ABS ou painel", hz, estado: "nao_aberto", sinais: [], obs: "Continua no barramento sem a DME (Rel. 008); origem exata ABS × painel não separada." })),
  ],

  // DIDs do painel confirmados no fio (Rel. 007, 4.1) — nao estao na tabela do MotoScan
  didsKombi: [
    ["D122", "Hodômetro", 4, "km", "responde"], ["E119", "Hodômetro (cópia)", 4, "km", "responde"],
    ["E064", "Tanque (sensor, bruto)", 4, "", "responde"], ["E068", "Tanque (bruto 2)", 2, "", "responde"],
    ["E127", "Marcha (painel)", 1, "", "responde"], ["F190", "VIN", 17, "", "responde"], ["F18B", "Data de fabricação", 3, "", "responde"],
  ],

  // sinal UDS -> canal do app (os demais viram canais "uds_<did>_<sinal>")
  sinalParaCanal: {
    STAT_DREHZAHL_MOTOR_WERT: "rpm_motor", STAT_TEMPERATUR_MOTOR_WERT: "temp_motor", STAT_TEMPERATUR_ANSAUGLUFT_WERT: "temp_ar",
    STAT_TEMPERATUR_OEL_WERT: "temp_oleo", STAT_GETRIEBE_ISTGANG: "marcha", STAT_FAHRWERTGEBER_ISTWERT_WERT: "punho_acel",
    STAT_SPANNUNG_BATTERIE_WERT: "tensao_bat", STAT_EINSPRITZUNG_DAUER_BANK1_WERT: "inj_ecu_ms", STAT_DRUCK_KRAFTSTOFF_WERT: "press_comb",
    STAT_GESCHWINDIGKEIT_RAD_VORNE_WERT: "abs_v_diant", STAT_GESCHWINDIGKEIT_RAD_HINTEN_WERT: "abs_v_tras", STAT_GESCHWINDIGKEIT_FZG_WERT: "abs_v_veic",
  },

  // conjuntos prontos de perguntas (usam a faixa 0x64xx, que e a que responde no fio)
  presets: {
    "MPC mínimo": [["DME", "6403"], ["DME", "6400"], ["DME", "6493"], ["DME", "6413"], ["DME", "6411"], ["ABS", "E0DD"]],
    "Motor completo": [["DME", "6400"], ["DME", "6402"], ["DME", "6403"], ["DME", "6404"], ["DME", "6410"], ["DME", "6411"], ["DME", "6413"], ["DME", "6493"]],
    "Consumo (validação offline)": [["DME", "6403"], ["DME", "6493"], ["KOMBI", "D122"], ["KOMBI", "E064"]],
  },

  // tempo estimado de UMA pergunta/resposta (Rel. 007): 24,1 ms + 8,25 ms por quadro de continuacao
  rttMs(bytesResposta) {
    const util = bytesResposta + 3; // 0x62 + DID
    const cfs = util <= 6 ? 0 : Math.ceil((util - 5) / 6); // FF leva 5 B uteis (com byte de alvo), CF leva 6
    return 24.1 + 8.25 * cfs;
  },
};

// Canais extras que o ABS fornece por UDS (entram no catalogo de canais)
LAV.CAN_CANAIS_EXTRA = [
  ["abs_v_diant", "Velocidade da roda dianteira (ABS)", "km/h"],
  ["abs_v_tras", "Velocidade da roda traseira (ABS)", "km/h"],
  ["abs_v_veic", "Velocidade do veículo (ABS)", "km/h"],
];
for (const [id, rotulo, unidade] of LAV.CAN_CANAIS_EXTRA) {
  if (LAV.variavel[id]) continue;
  const v = { id, rotulo, unidade, fonte: "uds", taxa: "polling (a medir)", tipo: "medido", estado: "nao_integrado", faixa: [0, 250], casas: 1, csv: [rotulo, id], obs: "DID 0xE0DD do ABS (alvo 0x29), bruto/100. Tabela MotoScan, não confirmado no fio." };
  LAV.VARIAVEIS.push(v); LAV.variavel[id] = v;
}

// lista de DIDs por ECU, agrupada (um DID tem varios sinais)
LAV.CAN.dids = (() => {
  const porChave = new Map();
  for (const [did, ecu, tabela, sinal, sinalPt, off, tam, sg, f1, f2, ofs, estado] of LAV.CAN_DIDS || []) {
    const k = `${ecu}:${did}`;
    if (!porChave.has(k)) porChave.set(k, { ecu, did, tabela, estado, sinais: [], bytes: 0 });
    const d = porChave.get(k);
    d.sinais.push({ sinal, nome: sinalPt, off, tam, sg, f1, f2, ofs });
    d.bytes = Math.max(d.bytes, off + tam);
  }
  for (const [did, nome, tam, unidade, estado] of LAV.CAN.didsKombi) {
    porChave.set(`KOMBI:${did}`, { ecu: "KOMBI", did, tabela: "KOMBI (sweep Rel. 007)", estado, bytes: tam, sinais: [{ sinal: nome, nome, off: 0, tam, sg: 0, f1: 1, f2: 1, ofs: 0, unidade }] });
  }
  return [...porChave.values()];
})();
