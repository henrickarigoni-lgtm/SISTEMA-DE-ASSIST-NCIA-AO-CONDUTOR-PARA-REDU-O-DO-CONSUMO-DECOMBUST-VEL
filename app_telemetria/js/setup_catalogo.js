// =====================================================================================
// SETUP: catalogo dos parametros de PILOTO, MOTO e SENSORES. As telas de Caracterizacao
// sao GERADAS daqui (mesma ideia do catalogo de canais).
//
// Campo: { id, rotulo, unidade, faixa:[min,max], dica, ref?, refValor?, padrao? }
//   ref      = referencia bibliografica/fonte onde o valor tipico pode ser conferido
//   refValor = faixa tipica da referencia, em TEXTO (nunca vira valor do piloto sozinha)
//   padrao   = valor inicial vindo de fonte CONFERIDA: { valor, origem, fonte, confianca }
//
// Cada valor salvo: { valor, origem, fonte, confianca }
//   origem:    medido | informado | literatura | fabricante | estimado
//   confianca: validado | a_verificar | nao_validado
// Valor vazio = nao informado (nulo). Nada e inventado: sem fonte conferida, o campo nasce vazio.
// =====================================================================================
"use strict";

LAV.ORIGENS = { medido: "medido", informado: "informado", literatura: "literatura", fabricante: "fabricante", estimado: "estimado" };
LAV.CONFIANCAS = { validado: "validado", a_verificar: "a verificar", nao_validado: "não validado" };

const _REF = {
  green2000: "Green, M. (2000). \"How long does it take to stop?\" Methodological analysis of driver perception-brake times. Transportation Human Factors, 2(3), 195–216.",
  cossalter: "Cossalter, V. (2006). Motorcycle Dynamics, 2ª ed. Lulu.",
  sharp2007: "Sharp, R. S. (2007). Motorcycle steering control by road preview. J. Dyn. Sys., Meas., Control, 129(4), 373–381.",
  bmwca: "BMW Motorrad Canadá — G 310 GS, Data & equipment (https://bmw-motorrad.ca/en/models/adventure/g310gs/technicaldata.html), consultado em 2026-11-06.",
  bmwsheet: "Ficha técnica BMW G 310 GS (MY2017–2022), reproduzida em motorcyclespecs.co.za/model/bmw/bmw-g310gs-22.html e Wikipedia (BMW G 310 GS), consultadas em 2026-11-06. Conferir no manual do proprietário.",
  advpulse: "ADV Pulse (2016), lançamento G 310 GS: 169,5 kg sem carga segundo DIN (https://www.advpulse.com/adv-bikes/new-2017-bmw-g310gs-unveiled-at-eicma/), consultado em 2026-11-06.",
  mapc: "codigo_anderson/esp32_g310_sniffer/main/map_channel.c",
};

LAV.SETUP = {
  piloto: {
    titulo: "Piloto",
    secoes: [
      { titulo: "Antropometria (medir)", campos: [
        { id: "massa", rotulo: "Massa do piloto", unidade: "kg", faixa: [35, 160], dica: "Balança, sem equipamento." },
        { id: "massa_equip", rotulo: "Massa do equipamento", unidade: "kg", faixa: [0, 25], dica: "Capacete, jaqueta, botas, mochila." },
        { id: "estatura", rotulo: "Estatura", unidade: "m", faixa: [1.4, 2.1] },
        { id: "h_cg_piloto", rotulo: "Altura do CG do piloto sentado", unidade: "m", faixa: [0.6, 1.4], dica: "Em relação ao solo, na posição de pilotagem.", ref: _REF.cossalter },
      ] },
      { titulo: "Comportamento (literatura → depois medir nos ensaios)", campos: [
        { id: "t_reacao", rotulo: "Tempo de percepção-reação", unidade: "s", faixa: [0.3, 3], dica: "Usado como atraso da resposta do piloto no MPC/SIL.", ref: _REF.green2000, refValor: "≈0,7–0,75 s (esperado); ≈1,25 s (inesperado); ≈1,5 s (surpresa)" },
        { id: "t_preview", rotulo: "Tempo de preview do traçado", unidade: "s", faixa: [0.2, 5], dica: "Horizonte que o piloto \"olha à frente\". Bom candidato a horizonte do MPC.", ref: _REF.sharp2007, refValor: "a extrair da referência" },
        { id: "ay_max", rotulo: "Aceleração lateral máxima confortável", unidade: "m/s²", faixa: [1, 12], dica: "Medir pela IMU nos ensaios (percentil 95 em curva).", ref: _REF.cossalter, refValor: "a extrair da referência" },
        { id: "ax_frenagem", rotulo: "Desaceleração máxima usada na frenagem", unidade: "m/s²", faixa: [1, 12], dica: "Medir pela IMU/pressão de freio nos ensaios." },
        { id: "incl_max", rotulo: "Inclinação máxima usada", unidade: "°", faixa: [5, 60], dica: "Medir pelo roll da IMU nos ensaios." },
      ] },
      { titulo: "Perfil", campos: [
        { id: "experiencia", rotulo: "Experiência", unidade: "", tipo: "opcoes", opcoes: ["iniciante", "intermediário", "avançado"] },
        { id: "anos_pilotagem", rotulo: "Anos de pilotagem", unidade: "anos", faixa: [0, 70] },
      ] },
    ],
  },
  moto: {
    titulo: "Moto",
    secoes: [
      { titulo: "Identificação", campos: [
        { id: "modelo", rotulo: "Modelo / ano", unidade: "", tipo: "texto",
          padrao: { valor: "BMW G 310 GS 2022", origem: "informado", fonte: "moto do projeto", confianca: "validado" } },
        { id: "vin", rotulo: "VIN (lido do CAN, ID 0x380)", unidade: "", tipo: "texto", dica: "O ESP32 já lê parte do VIN no broadcast da DME." },
      ] },
      { titulo: "Massa e geometria", campos: [
        { id: "massa_moto", rotulo: "Massa em ordem de marcha (DIN, 90% de combustível)", unidade: "kg", faixa: [120, 250], dica: "BMW: 169,5 kg. Alguns sites citam 175 kg (outra norma/ano). Pesar a moto do projeto.", ref: _REF.bmwsheet,
          padrao: { valor: 169.5, origem: "fabricante", fonte: _REF.bmwsheet + " / " + _REF.advpulse, confianca: "a_verificar" } },
        { id: "entre_eixos", rotulo: "Entre-eixos", unidade: "m", faixa: [1.2, 1.7], ref: _REF.bmwca,
          padrao: { valor: 1.42, origem: "fabricante", fonte: _REF.bmwca, confianca: "a_verificar" } },
        { id: "ang_cabeca", rotulo: "Ângulo da coluna de direção", unidade: "°", faixa: [55, 70], ref: _REF.bmwca,
          padrao: { valor: 63.3, origem: "fabricante", fonte: _REF.bmwca, confianca: "a_verificar" } },
        { id: "trail", rotulo: "Trail (avanço)", unidade: "mm", faixa: [50, 150], ref: _REF.bmwca,
          padrao: { valor: 98, origem: "fabricante", fonte: _REF.bmwca, confianca: "a_verificar" } },
        { id: "dist_diant", rotulo: "Carga no eixo dianteiro", unidade: "%", faixa: [30, 70], dica: "Duas balanças, moto na vertical, com piloto." },
        { id: "h_cg_moto", rotulo: "Altura do CG da moto", unidade: "m", faixa: [0.3, 1], dica: "Método de inclinação na balança.", ref: _REF.cossalter },
      ] },
      { titulo: "Rodas e pneus", campos: [
        { id: "pneu_diant", rotulo: "Medida do pneu dianteiro", unidade: "", tipo: "texto",
          dica: "Vem escrita na lateral do pneu. Ex.: 110/80 R19 = 110 mm de largura, flanco com 80% da largura, roda (aro) de 19 polegadas.",
          info: (v) => LAV.pneuTexto(v("pneu_diant")),
          padrao: { valor: "110/80 R19", origem: "fabricante", fonte: _REF.bmwsheet, confianca: "a_verificar" } },
        { id: "pneu_tras", rotulo: "Medida do pneu traseiro", unidade: "", tipo: "texto",
          dica: "Mesma leitura do dianteiro (ex.: 150/70 R17).",
          info: (v) => LAV.pneuTexto(v("pneu_tras")),
          padrao: { valor: "150/70 R17", origem: "fabricante", fonte: _REF.bmwsheet, confianca: "a_verificar" } },
        { id: "raio_diant", rotulo: "Raio da roda dianteira, com a moto carregada", unidade: "m", faixa: [0.25, 0.4],
          dica: "Do centro da roda até o chão, com o piloto em cima. Para medir: marque o pneu, role a moto 1 volta e divida a distância por 6,283 (2π).",
          info: (v) => LAV.raioRef(v("pneu_diant")) },
        { id: "raio_tras", rotulo: "Raio da roda traseira, com a moto carregada", unidade: "m", faixa: [0.25, 0.4],
          dica: "Mesma medição na roda traseira. É o raio que converte os pulsos do sensor Hall em velocidade.",
          info: (v) => LAV.raioRef(v("pneu_tras")) },
      ] },
      { titulo: "Transmissão e motor", campos: [
        { id: "n_marchas", rotulo: "Número de marchas", unidade: "", faixa: [4, 6], padrao: { valor: 6, origem: "fabricante", fonte: _REF.bmwsheet, confianca: "a_verificar" } },
        { id: "rel_primaria", rotulo: "Relação primária", unidade: "", faixa: [1, 5], dica: "Nenhuma fonte pública consultada traz as relações: manual de serviço (pasta 8 está vazia)." },
        ...[1, 2, 3, 4, 5, 6].map((k) => ({ id: `rel_m${k}`, rotulo: `Relação da ${k}ª marcha`, unidade: "", faixa: [0.4, 4] })),
        { id: "rel_final", rotulo: "Relação final (coroa/pinhão)", unidade: "", faixa: [1, 5] },
        { id: "pot_max", rotulo: "Potência máxima", unidade: "kW", faixa: [10, 50], padrao: { valor: 25, origem: "fabricante", fonte: _REF.bmwsheet, confianca: "a_verificar" } },
        { id: "pot_rpm", rotulo: "Rotação da potência máxima", unidade: "rpm", faixa: [5000, 11000], padrao: { valor: 9500, origem: "fabricante", fonte: _REF.bmwsheet, confianca: "a_verificar" } },
        { id: "torque_max", rotulo: "Torque máximo", unidade: "N·m", faixa: [10, 50], padrao: { valor: 28, origem: "fabricante", fonte: _REF.bmwsheet, confianca: "a_verificar" } },
        { id: "torque_rpm", rotulo: "Rotação do torque máximo", unidade: "rpm", faixa: [3000, 10000], padrao: { valor: 7500, origem: "fabricante", fonte: _REF.bmwsheet, confianca: "a_verificar" } },
        { id: "tanque", rotulo: "Capacidade do tanque", unidade: "L", faixa: [5, 30], padrao: { valor: 11, origem: "fabricante", fonte: _REF.bmwsheet, confianca: "a_verificar" } },
      ] },
      { titulo: "Resistências ao movimento", campos: [
        { id: "cda", rotulo: "Área × coef. de arrasto (CdA), moto + piloto", unidade: "m²", faixa: [0.2, 1.2], dica: "Ensaio de desaceleração livre (coast-down).", ref: _REF.cossalter },
        { id: "crr", rotulo: "Coef. de resistência ao rolamento", unidade: "", faixa: [0.005, 0.05], dica: "Coast-down em baixa velocidade." },
      ] },
      { titulo: "Injeção (modelo de consumo)", campos: [
        { id: "inj_vazao", rotulo: "Vazão estática estimada do bico", unidade: "mL/min", faixa: [100, 400],
          dica: "Estimativa de 210–215 mL/min; o perfil usa 212,5 mL/min. Ainda não foi medida em bancada. Registre também a pressão diferencial para substituir esta estimativa." },
        { id: "inj_tmorto", rotulo: "Tempo morto (curva genérica de referência)", unidade: "", tipo: "tabela",
          colunas: [{ rotulo: "Tensão da bateria", unidade: "V", faixa: [6, 18] }, { rotulo: "Tempo morto", unidade: "ms", faixa: [0, 3] }],
          sugestaoX: [8, 9, 10, 11, 12, 13, 14, 15, 16],
          dica: "Comparador Bosch EV6 0 280 156 086, a 3 bar e 294 mL/min; cerca de 38% acima da vazão estimada. Curva genérica, não calibrada para o bico da BMW. Entre pontos o app interpola em linha reta." },
        { id: "inj_pressao", rotulo: "Pressão de combustível", unidade: "bar", faixa: [1, 6] },
      ] },
      { titulo: "Freio dianteiro (modelo térmico)", campos: [
        { id: "disco_diam", rotulo: "Diâmetro do disco", unidade: "mm", faixa: [200, 400] },
        { id: "disco_massa", rotulo: "Massa do disco", unidade: "kg", faixa: [0.3, 3] },
      ] },
    ],
  },
  sensores: {
    titulo: "Sensores e calibração",
    secoes: [
      { titulo: "Freio e direção", campos: [
        { id: "freio_ganho", rotulo: "Transdutor de freio: ganho", unidade: "bar/V", faixa: [0, 500] },
        { id: "freio_offset", rotulo: "Transdutor de freio: offset", unidade: "V", faixa: [-1, 5] },
        { id: "esterc_zero", rotulo: "AS5600: leitura com guidão reto", unidade: "°", faixa: [0, 360] },
      ] },
      { titulo: "Roda (Hall)", campos: [
        { id: "hall_pulsos", rotulo: "Pulsos por volta da roda", unidade: "", faixa: [1, 100] },
      ] },
      { titulo: "MAP", campos: [
        { id: "map_a", rotulo: "MAP: P = (V + a)/b → a", unidade: "V", faixa: [-5, 5], ref: _REF.mapc,
          padrao: { valor: 1.22, origem: "estimado", fonte: _REF.mapc + " (curva do datasheet; tabela diverge até 13 kPa)", confianca: "a_verificar" } },
        { id: "map_b", rotulo: "MAP: P = (V + a)/b → b", unidade: "V/kPa", faixa: [0.001, 1], ref: _REF.mapc,
          padrao: { valor: 0.0564, origem: "estimado", fonte: _REF.mapc, confianca: "a_verificar" } },
      ] },
      { titulo: "Montagem", campos: [
        { id: "imu_orient", rotulo: "Orientação da IMU", unidade: "", tipo: "opcoes", opcoes: ["X para frente, Z para cima", "outra (descrever nas notas)"] },
        { id: "termopar_local", rotulo: "Termopar instalado em", unidade: "", tipo: "opcoes", opcoes: ["pastilha", "disco"],
          padrao: { valor: "pastilha", origem: "informado", fonte: "levantamento do projeto", confianca: "validado" } },
      ] },
    ],
  },
};

// ---- calculos usados pelos campos ----
// "110/80 R19", "110/80-19", "150/70ZR17" -> { larg mm, perfil %, aro pol, raio m (nominal, sem carga) }
LAV.pneu = (txt) => {
  const m = /(\d{2,3})\s*\/\s*(\d{2,3})\s*[-\s]*Z?R?[-\s]*(\d{2})/i.exec(String(txt || ""));
  if (!m) return null;
  const larg = +m[1], perfil = +m[2], aro = +m[3];
  return { larg, perfil, aro, flanco: (larg * perfil) / 100, raio: (aro * 25.4) / 2000 + (larg * perfil) / 100000 };
};
LAV.pneuTexto = (txt) => {
  const p = LAV.pneu(txt);
  return p ? `Largura ${p.larg} mm · flanco ${p.flanco.toFixed(0)} mm · aro ${p.aro}" → raio nominal ${p.raio.toFixed(3).replace(".", ",")} m` : "";
};
LAV.raioRef = (txt) => {
  const p = LAV.pneu(txt);
  return p ? `Referência pela medida do pneu: ${p.raio.toFixed(3).replace(".", ",")} m sem carga (com carga fica alguns mm menor).` : "";
};
// Tabela [[x, y], ...] (vazios ignorados): interpolacao linear; fora da faixa usa o ponto da ponta e avisa.
LAV.interpTabela = (tab, x) => {
  const pts = (Array.isArray(tab) ? tab : []).filter((p) => p && Number.isFinite(+p[0]) && p[0] !== "" && Number.isFinite(+p[1]) && p[1] !== "")
    .map(([a, b]) => [+a, +b]).sort((a, b) => a[0] - b[0]);
  if (!pts.length || !Number.isFinite(x)) return null;
  if (x <= pts[0][0]) return { valor: pts[0][1], fora: x < pts[0][0] };
  const n = pts.length - 1;
  if (x >= pts[n][0]) return { valor: pts[n][1], fora: x > pts[n][0] };
  for (let i = 1; i <= n; i++) if (x <= pts[i][0]) {
    const [x0, y0] = pts[i - 1], [x1, y1] = pts[i];
    return { valor: x1 === x0 ? y1 : y0 + ((y1 - y0) * (x - x0)) / (x1 - x0), fora: false };
  }
  return null;
};
LAV.pontosTabela = (tab) => (Array.isArray(tab) ? tab : []).filter((p) => p && p[0] !== "" && p[1] !== "" && Number.isFinite(+p[0]) && Number.isFinite(+p[1])).length;
// tempo morto (ms) do bico na tensao v (V), pelo perfil de moto ativo; null se nao cadastrado
LAV.tempoMorto = (v) => LAV.interpTabela(LAV.armazem.ativo("moto")?.valores.inj_tmorto?.valor, v)?.valor ?? null;

// lista plana de campos de um tipo (piloto/moto/sensores)
LAV.camposSetup = (tipo) => LAV.SETUP[tipo].secoes.flatMap((s) => s.campos);
