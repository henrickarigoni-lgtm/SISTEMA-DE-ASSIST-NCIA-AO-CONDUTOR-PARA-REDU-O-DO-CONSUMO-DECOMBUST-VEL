// =====================================================================================
// CANAIS: catalogo UNIFICADO dos canais do projeto (Lucas + Anderson).
// Completa LAV.VARIAVEIS (catalogo.js) com origem, taxa, tipo de medida e estado,
// e acrescenta os canais do ESP32 do Anderson (CAN, bico injetor, MAP).
//
// Regras:
//   - tipo:   "medido" (sai do sensor), "calculado" (conta exata sobre medidas),
//             "estimado" (depende de modelo/calibracao)
//   - estado: "disponivel"     chega ao app hoje (CSV do Lucas / backend)
//             "nao_validado"   chega, mas ha suspeita no dado (ver obs)
//             "nao_integrado"  existe no ESP32, mas ainda nao chega ao Pi/app
//             "indisponivel"   depende de calibracao/hardware que nao existe ainda
//   - taxa:   taxa NOMINAL (do codigo/datasheet). A taxa OBSERVADA e medida em cada ensaio
//             (LAV.sessoes) e mostrada em "Ensaios e Dados".
//   - faixa:  faixa fisicamente plausivel. Fora dela o dado NAO e apagado: so e marcado.
// Ausencia de dado = NaN (nulo) + estado. Nada de -99.
// =====================================================================================
"use strict";

LAV.FONTES = {
  imu: "IMU WitMotion WTGAHRS: acelerômetro, giroscópio, ângulos e magnetômetro (UART0) — rustfied",
  wit: "Módulo WitMotion WTGAHRS: sensores auxiliares (temp. interna do chip, barômetro) — rustfied",
  gps: "GPS do módulo WitMotion — rustfied",
  ads: "ADS1115 canal P0 (I2C) — rustfied",
  as5600: "AS5600 encoder (I2C) — rustfied",
  hall: "Sensor Hall A3144 GPIO21 — rustfied",
  termopar: "MAX6675 termopar (bit-bang) — rustfied",
  can: "ESP32 — CAN da moto (broadcast)",
  uds: "ESP32 — UDS ReadDataByIdentifier na DME",
  bico: "ESP32 — canal analógico do bico injetor",
  map: "ESP32 — sensor MAP (canal analógico)",
};

// [id, fonte, taxa nominal (Hz ou texto), tipo, estado, [min, max], observacao]
const _META = [
  ["acel_x", "imu", "200 no sensor; ~10 no pipeline", "medido", "disponivel", [-60, 60], ""],
  ["acel_y", "imu", "200 no sensor; ~10 no pipeline", "medido", "disponivel", [-60, 60], ""],
  ["acel_z", "imu", "200 no sensor; ~10 no pipeline", "medido", "disponivel", [-60, 60], ""],
  ["vel_x", "imu", "200 / ~10", "medido", "disponivel", [-2000, 2000], ""],
  ["vel_y", "imu", "200 / ~10", "medido", "disponivel", [-2000, 2000], ""],
  ["vel_z", "imu", "200 / ~10", "medido", "disponivel", [-2000, 2000], ""],
  ["roll", "imu", "200 / ~10", "medido", "disponivel", [-180, 180], "Inclinação (rolagem) depende da orientação de montagem da IMU."],
  ["pitch", "imu", "200 / ~10", "medido", "disponivel", [-180, 180], ""],
  ["yaw", "imu", "200 / ~10", "medido", "disponivel", [-180, 180], "Coluna \"Yall\" nos CSV antigos."],
  ["mag_x", "imu", "200 / ~10", "medido", "nao_validado", [-5000, 5000], "Original aplicava escala de ângulo ao campo magnético (integrado/README)."],
  ["mag_y", "imu", "200 / ~10", "medido", "nao_validado", [-5000, 5000], "Idem mag_x."],
  ["mag_z", "imu", "200 / ~10", "medido", "nao_validado", [-5000, 5000], "Idem mag_x."],
  ["temp", "wit", "200 / ~10", "medido", "disponivel", [-20, 90], "Sensor interno do chip do módulo (usado na compensação da IMU). NÃO é temperatura ambiente, de motor nem de freio."],
  ["press_ar", "wit", "200 / ~10", "medido", "nao_validado", [0, 2], "Unidade não confirmada no código do Lucas."],
  ["altitude", "wit", "200 / ~10", "medido", "nao_validado", [-500, 3000], "CSV antigo grava int32 sem sinal; convertido na leitura."],
  ["lat", "gps", "1–10 (módulo)", "medido", "nao_validado", [-90, 90], "CSV antigo grava int32 sem sinal em ddmm.mmmmm; convertido na leitura (integrado/README)."],
  ["long", "gps", "1–10 (módulo)", "medido", "nao_validado", [-180, 180], "Idem latitude."],
  ["veloc", "gps", "1–10 (módulo)", "medido", "disponivel", [0, 250], ""],
  ["veloc_hall", "hall", "por pulso", "calculado", "nao_validado", [0, 250], "Calculada de pulsos do Hall e raio da roda. Valores ~1447 em dados15.csv: suspeita de estouro sem pulsos."],
  ["rot", "hall", "por pulso", "calculado", "nao_validado", [0, 3000], "Rotação da RODA (não do motor). 12000 repetido em dados15.csv: suspeita de valor de estouro."],
  ["esterc", "as5600", "~10", "medido", "nao_validado", [0, 360], "Ângulo bruto do encoder; falta offset de zero (calibração)."],
  ["termopar1", "termopar", "~4 (MAX6675)", "medido", "disponivel", [-10, 700], "Mede a PASTILHA, não o disco. Não usar para validar temperatura do disco."],
  ["brake_pressure", "ads", "~10", "medido", "nao_validado", [0, 200], "Depende da calibração ganho/offset do transdutor."],
];

// Canais novos (ESP32 do Anderson): [id, rotulo, unidade, fonte, taxa, tipo, estado, faixa, obs, casas]
const _NOVOS = [
  ["rpm_motor", "Rotação do motor", "rpm", "uds", "polling (a medir)", "medido", "nao_integrado", [0, 11000], "DID 0x6203 STAT_DREHZAHL_MOTOR_WERT, bruto/4. IDs 0x194/0x293 são candidatos no broadcast, não abertos.", 0],
  ["acelerador", "Acelerador (CAN 0x110)", "%", "can", 100, "medido", "nao_integrado", [0, 100], "Byte 5 do ID 0x110 (202 passos). Escala em % ainda não calibrada.", 1],
  ["punho_acel", "Punho do acelerador (DID)", "%", "uds", "polling (a medir)", "medido", "nao_integrado", [0, 100], "DID 0x6211, bruto*1600/65536.", 1],
  ["marcha", "Marcha engatada", "", "uds", "polling (a medir)", "medido", "nao_integrado", [0, 6], "DID 0x6213 STAT_GETRIEBE_ISTGANG.", 0],
  ["temp_motor", "Temperatura do motor", "°C", "uds", "polling (a medir)", "medido", "nao_integrado", [-30, 150], "DID 0x6200, bruto*0,05.", 1],
  ["temp_ar", "Temperatura do ar de admissão", "°C", "uds", "polling (a medir)", "medido", "nao_integrado", [-30, 100], "DID 0x6200, bruto*0,05.", 1],
  ["temp_oleo", "Temperatura do óleo", "°C", "uds", "polling (a medir)", "medido", "nao_integrado", [-30, 160], "DID 0x6200, bruto*0,05.", 1],
  ["press_comb", "Pressão de combustível (DID)", "?", "uds", "polling (a medir)", "medido", "nao_integrado", [0, 1000], "DID 0x6202, bruto/5. Unidade a confirmar.", 1],
  ["tensao_bat", "Tensão da bateria", "V", "uds", "polling (a medir)", "medido", "nao_integrado", [0, 18], "DID 0x6204, bruto/1000.", 2],
  ["inj_ecu_ms", "Duração da injeção (ECU)", "ms", "uds", "polling (a medir)", "medido", "nao_integrado", [0, 30], "DID 0x620D banco 1, bruto*8/1000. É o valor COMANDADO pela ECU.", 3],
  ["map_kpa", "Pressão no coletor (MAP)", "kPa", "map", "1 por admissão (11,7 Hz a 1400 rpm; 50 Hz a 6000 rpm)", "medido", "nao_integrado", [10, 110], "map_channel.c: P = (V + 1,22)/0,0564. Equação da tabela diverge até 13 kPa no meio da faixa.", 1],
  ["bico_largura_ms", "Bico: largura do pulso (50%)", "ms", "bico", "1 por injeção", "medido", "nao_integrado", [0, 30], "Medida DIRETA no sinal elétrico do bico (bico_channel.c, linha $I).", 3],
  ["bico_periodo_ms", "Bico: período entre injeções", "ms", "bico", "1 por injeção", "medido", "nao_integrado", [5, 2000], "Medida DIRETA.", 2],
  ["bico_duty_pct", "Bico: duty cycle", "%", "bico", "1 por injeção", "calculado", "nao_integrado", [0, 100], "Calculado: largura / período × 100.", 1],
  ["rpm_bico", "Rotação estimada pelo bico", "rpm", "bico", "1 por injeção", "calculado", "nao_integrado", [0, 11000], "Calculado: 120000 / período[ms] (motor 4 tempos, 1 injeção a cada 2 voltas).", 0],
  ["vazao_comb", "Vazão de combustível", "g/s", "bico", "1 por injeção", "estimado", "indisponivel", [0, 5], "Estimado: q_estática × (largura − tempo morto) / período. Falta calibrar vazão estática, tempo morto e pressão.", 3],
];

for (const [id, fonte, taxa, tipo, estado, faixa, obs] of _META) {
  Object.assign(LAV.variavel[id], { fonte, taxa, tipo, estado, faixa, obs });
}
for (const [id, rotulo, unidade, fonte, taxa, tipo, estado, faixa, obs, casas] of _NOVOS) {
  const v = { id, rotulo, unidade, fonte, taxa, tipo, estado, faixa, obs, casas, csv: [rotulo, id] };
  LAV.VARIAVEIS.push(v);
  LAV.variavel[id] = v;
}

LAV.GRUPOS.push(
  { id: "motor", titulo: "MOTOR", variaveis: ["rpm_motor", "acelerador", "marcha", "temp_motor"], tempoReal: false },
  { id: "admissao", titulo: "ADMISSÃO E INJEÇÃO", variaveis: ["map_kpa", "bico_largura_ms", "bico_duty_pct", "inj_ecu_ms"], tempoReal: false },
);
LAV.grupo = Object.fromEntries(LAV.GRUPOS.map((g) => [g.id, g]));

// Estado do canal: cor reservada para estado (nunca usada como cor de serie), sempre com o rotulo.
LAV.ESTADOS = {
  disponivel: { rotulo: "disponível", cor: "#0ca30c" },
  nao_validado: { rotulo: "não validado", cor: "#fab219" },
  nao_integrado: { rotulo: "não integrado", cor: "#898781" },
  indisponivel: { rotulo: "indisponível", cor: "#d03b3b" },
};

// Canal que nao esta no catalogo (sinal UDS novo vindo da ponte, byte cru do CAN, coluna de um
// log): entra na hora, marcado como "nao validado". Nunca substitui um canal que ja existe.
LAV.registrarCanal = (id, d = {}) => {
  if (LAV.variavel[id]) return LAV.variavel[id];
  const v = { id, rotulo: d.rotulo || id, unidade: d.unidade || "", fonte: d.fonte || "uds", taxa: d.taxa || "do registro", tipo: d.tipo || "medido",
    estado: d.estado || "nao_validado", faixa: d.faixa || null, casas: d.casas ?? 2, csv: [id], obs: d.obs || "", grupo: d.grupo || null, dinamico: true };
  LAV.VARIAVEIS.push(v); LAV.variavel[id] = v;
  return v;
};

// true se o valor esta na faixa plausivel do canal (NaN = sem dado, nao conta como fora)
LAV.naFaixa = (id, v) => {
  const f = LAV.variavel[id]?.faixa;
  return !f || Number.isNaN(v) || (v >= f[0] && v <= f[1]);
};
