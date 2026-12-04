// =====================================================================================
// CATALOGO: fonte unica de verdade de tudo que o app mostra.
// Cada tela (Tempo Real, Graficos, Logs) e GERADA a partir destas duas listas.
// Para incluir um sensor novo: acrescentar uma linha em VARIAVEIS e, se for o caso,
// coloca-lo num GRUPO. Nenhuma tela precisa ser editada.
// =====================================================================================
"use strict";
window.LAV = window.LAV || {};

// Cores das series, iguais as do app do Lucas (yellow[500], greenAccent, blue[500])
LAV.CORES = ["#ffeb3b", "#69f0ae", "#2196f3", "#ff8a65", "#ce93d8"];

// id     = nome do campo no JSON enviado pelo rustfied (sensor.rs, get_json)
// csv    = nomes possiveis da coluna nos CSV (o backend renomeia; arquivos antigos variam)
// casas  = casas decimais na tela
LAV.VARIAVEIS = [
  { id: "acel_x", rotulo: "Aceleração X", unidade: "m/s²", csv: ["Aceleracao X"] },
  { id: "acel_y", rotulo: "Aceleração Y", unidade: "m/s²", csv: ["Aceleracao Y"] },
  { id: "acel_z", rotulo: "Aceleração Z", unidade: "m/s²", csv: ["Aceleracao Z"] },
  { id: "vel_x", rotulo: "Velocidade X", unidade: "graus/s", csv: ["Velocidade X"] },
  { id: "vel_y", rotulo: "Velocidade Y", unidade: "graus/s", csv: ["Velocidade Y"] },
  { id: "vel_z", rotulo: "Velocidade Z", unidade: "graus/s", csv: ["Velocidade Z"] },
  { id: "roll", rotulo: "Roll", unidade: "°", csv: ["Roll"] },
  { id: "pitch", rotulo: "Pitch", unidade: "°", csv: ["Pitch"] },
  { id: "yaw", rotulo: "Yaw", unidade: "°", csv: ["Yall", "Yaw"] },
  { id: "veloc", rotulo: "Velocidade GPS", unidade: "km/h", csv: ["Velocidade GPS"] },
  { id: "veloc_hall", rotulo: "Velocidade Hall", unidade: "km/h", csv: ["Velocidade Hall", "Velocidade:"] },
  { id: "rot", rotulo: "Rotação da roda", unidade: "RPM", csv: ["RPM"] },
  { id: "esterc", rotulo: "Esterçamento", unidade: "°", csv: ["Angulo"] },
  { id: "termopar1", rotulo: "Temperatura da Pastilha", unidade: "°C", csv: ["Temperatura Disco"] },
  { id: "brake_pressure", rotulo: "Pressão do Freio", unidade: "bar", csv: ["Pressao Freio"] },
  { id: "long", rotulo: "Longitude", unidade: "", casas: 6, csv: ["Longitude"] },
  { id: "lat", rotulo: "Latitude", unidade: "", casas: 6, csv: ["Latitude"] },
  { id: "mag_x", rotulo: "Magnético X", unidade: "", csv: ["Magnetico X"] },
  { id: "mag_y", rotulo: "Magnético Y", unidade: "", csv: ["Magnetico Y"] },
  { id: "mag_z", rotulo: "Magnético Z", unidade: "", csv: ["Magnetico Z"] },
  { id: "temp", rotulo: "Temp. interna do módulo WitMotion", unidade: "°C", csv: ["Temperatura"] },
  { id: "press_ar", rotulo: "Pressão do ar (barômetro)", unidade: "", casas: 4, csv: ["Pressao do Ar"] },
  { id: "altitude", rotulo: "Altitude (barômetro)", unidade: "m", csv: ["Altitude"] },
];

// Categorias. A ordem aqui e a ordem dos cartoes na tela.
// tempoReal = aparece por padrao no Tempo Real (o usuario pode ligar/desligar cada cartao)
// estatisticas = mostra maxima/media/minima ao vivo (da primeira variavel do grupo)
// xy = grafico de dispersao (variaveis[0] no eixo x, variaveis[1] no eixo y)
LAV.GRUPOS = [
  { id: "acel", titulo: "ACELERAÇÃO", variaveis: ["acel_x", "acel_y", "acel_z"], tempoReal: true },
  { id: "velang", titulo: "VELOCIDADE ANGULAR", variaveis: ["vel_x", "vel_y", "vel_z"], tempoReal: true },
  { id: "eixo", titulo: "EIXO", variaveis: ["roll", "pitch", "yaw"], tempoReal: true },
  { id: "vellin", titulo: "VELOCIDADE LINEAR", variaveis: ["veloc", "veloc_hall"], tempoReal: true, estatisticas: true },
  { id: "temp", titulo: "TEMPERATURA DA PASTILHA (FREIO)", variaveis: ["termopar1"], tempoReal: true },
  { id: "freio", titulo: "PRESSÃO DO FREIO", variaveis: ["brake_pressure"], tempoReal: true },
  { id: "gps", titulo: "LOCALIZAÇÃO POR GPS", variaveis: ["long", "lat"], tempoReal: true, xy: true },
  { id: "direcao", titulo: "DIREÇÃO E RODA", variaveis: ["esterc", "rot"], tempoReal: true },
  { id: "mag", titulo: "MAGNETÔMETRO", variaveis: ["mag_x", "mag_y", "mag_z"], tempoReal: false },
  { id: "ambiente", titulo: "MÓDULO WITMOTION (TEMP. INTERNA E BARÔMETRO)", variaveis: ["temp", "press_ar", "altitude"], tempoReal: false },
];

// ---- Acesso rapido ----
LAV.variavel = Object.fromEntries(LAV.VARIAVEIS.map((v) => [v.id, v]));
LAV.grupo = Object.fromEntries(LAV.GRUPOS.map((g) => [g.id, g]));

// Converte o valor que chega (numero ou texto, ex.: "rot": "12.50") em numero ou null
LAV.numero = (v) => {
  const n = typeof v === "string" ? parseFloat(v) : v;
  return Number.isFinite(n) ? n : null;
};

LAV.formatar = (id, valor) => {
  const v = LAV.variavel[id];
  if (valor === null || valor === undefined) return "—";
  return `${valor.toFixed(v.casas ?? 2)}${v.unidade ? " " + v.unidade : ""}`;
};

// Preferencias do usuario (cartoes visiveis, series escondidas...). So conveniencia:
// se o navegador nao deixar salvar, o app funciona igual com os padroes.
LAV.prefs = {
  ler(chave, padrao) {
    try { const s = localStorage.getItem("lav." + chave); return s === null ? padrao : JSON.parse(s); }
    catch { return padrao; }
  },
  salvar(chave, valor) {
    try { localStorage.setItem("lav." + chave, JSON.stringify(valor)); } catch { /* sem armazenamento */ }
  },
};
