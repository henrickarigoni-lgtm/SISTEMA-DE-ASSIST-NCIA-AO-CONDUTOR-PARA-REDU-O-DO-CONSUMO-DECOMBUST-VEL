// LAV Telemetria (versao leve): mesma tela de Tempo Real do app Flutter do Lucas,
// em HTML + JavaScript puro. Recebe os dados do backend pelo Socket.IO (evento "send").
//
// Backend: o mesmo endereco da pagina. O nginx do Pi repassa /socket.io e /download
// para o backend (porta 3001), entao funciona dentro do Pi e por tunel SSH.
// Modo demonstracao (dados falsos, sem backend): abrir com ?demo=1
"use strict";

const BACKEND = location.protocol.startsWith("http") ? location.origin : "http://localhost:8080";
const DEMO = new URLSearchParams(location.search).has("demo");

// Cores das series, iguais as do app do Lucas (yellow[500], greenAccent, blue[500])
const COR = ["#ffeb3b", "#69f0ae", "#2196f3"];

// Cada cartao: titulo, campos do JSON do rustfied, rotulos, unidade e casas decimais.
// Mesma ordem e textos da tela "Tempo Real" do lavisualizar.
const CARTOES = [
  { titulo: "ACELERAÇÃO", campos: ["acel_x", "acel_y", "acel_z"],
    rotulos: ["Aceleração X", "Aceleração Y", "Aceleração Z"], unidade: "m/s²" },
  { titulo: "VELOCIDADE ANGULAR", campos: ["vel_x", "vel_y", "vel_z"],
    rotulos: ["Velocidade X", "Velocidade Y", "Velocidade Z"], unidade: "graus/s" },
  { titulo: "EIXO", campos: ["roll", "pitch", "yaw"],
    rotulos: ["Roll", "Pitch", "Yaw"], unidade: "°" },
  { titulo: "VELOCIDADE LINEAR", campos: ["veloc", "veloc_hall"],
    rotulos: ["Velocidade GPS", "Velocidade Hall"], unidade: "km/h", estatisticas: "veloc" },
  { titulo: "TEMPERATURA", campos: ["termopar1"],
    rotulos: ["Temperatura da Pastilha"], unidade: "°" },
  { titulo: "PRESSÃO DO FREIO", campos: ["brake_pressure"],
    rotulos: ["Pressão dos Freios"], unidade: "bar" },
  { titulo: "LOCALIZAÇÃO POR GPS", campos: ["long", "lat"],
    rotulos: ["Longitude", "Latitude"], unidade: "", casas: 6, modoXY: true },
];

const painel = document.getElementById("painel");
const graficos = [];
const saidas = {};                 // campo -> elemento do numero
const velStats = { max: -Infinity, min: Infinity, soma: 0, n: 0, el: null };

// ---------- Montagem da tela ----------
for (const c of CARTOES) {
  const cartao = document.createElement("section");
  cartao.className = "cartao";
  cartao.innerHTML = `<h2>${c.titulo}</h2><div class="valores"></div><canvas></canvas>`;
  const valores = cartao.querySelector(".valores");
  c.campos.forEach((campo, i) => {
    const d = document.createElement("div");
    d.innerHTML = `<div class="rotulo">${c.rotulos[i]}</div><div class="numero">—</div>`;
    // legenda: o rotulo tem a cor da linha correspondente no grafico
    if (!c.modoXY) d.querySelector(".rotulo").style.color = COR[i % COR.length];
    valores.appendChild(d);
    saidas[campo] = { el: d.querySelector(".numero"), unidade: c.unidade, casas: c.casas ?? 2 };
  });
  if (c.estatisticas) {
    const e = document.createElement("div");
    e.className = "estatisticas";
    e.innerHTML = `<div>Velocidade máxima<b>—</b></div><div>Velocidade média<b>—</b></div><div>Velocidade mínima<b>—</b></div>`;
    cartao.appendChild(e);
    velStats.el = e.querySelectorAll("b");
    velStats.campo = c.estatisticas;
  }
  painel.appendChild(cartao);
  const series = c.campos.map((campo, i) => ({ nome: c.rotulos[i], cor: COR[i % COR.length] }));
  graficos.push({ cartao: c, g: new Grafico(cartao.querySelector("canvas"), series, { modoXY: c.modoXY }) });
}

document.getElementById("baixar-csv").href = `${BACKEND}/download?collection=last`;

// ---------- Recebimento dos dados ----------
let recebidos = 0;

function numero(v) {
  const n = typeof v === "string" ? parseFloat(v) : v; // rot e veloc_hall vem como texto
  return Number.isFinite(n) ? n : null;
}

function receber(dado) {
  recebidos++;
  for (const [campo, s] of Object.entries(saidas)) {
    const n = numero(dado[campo]);
    s.el.textContent = n === null ? "—" : `${n.toFixed(s.casas)} ${s.unidade}`;
  }
  for (const { cartao, g } of graficos) {
    g.adicionar(cartao.campos.map((campo) => numero(dado[campo])));
  }
  const v = numero(dado[velStats.campo]);
  if (v !== null && velStats.el) {
    velStats.max = Math.max(velStats.max, v);
    velStats.min = Math.min(velStats.min, v);
    velStats.soma += v; velStats.n++;
    const [bmax, bmed, bmin] = velStats.el;
    bmax.textContent = `${velStats.max.toFixed(2)} km/h`;
    bmed.textContent = `${(velStats.soma / velStats.n).toFixed(2)} km/h`;
    bmin.textContent = `${velStats.min.toFixed(2)} km/h`;
  }
}

// Redesenha no ritmo da tela, so o que mudou
function quadro() {
  for (const { g } of graficos) g.desenhar();
  requestAnimationFrame(quadro);
}
requestAnimationFrame(quadro);
window.addEventListener("resize", () => graficos.forEach(({ g }) => (g.sujo = true)));

// ---------- Indicador de conexao e taxa de dados ----------
const ponto = document.getElementById("status-ponto");
const texto = document.getElementById("status-texto");
const taxa = document.getElementById("status-taxa");
function estado(ok, msg) { ponto.classList.toggle("ok", ok); texto.textContent = msg; }
let ultimaContagem = 0;
setInterval(() => {
  taxa.textContent = `${recebidos - ultimaContagem} dados/s`;
  ultimaContagem = recebidos;
}, 1000);

// ---------- Conexao com o backend (Socket.IO) ----------
function conectar() {
  // O proprio backend serve o cliente Socket.IO em /socket.io/socket.io.js (funciona sem internet)
  const s = document.createElement("script");
  s.src = `${BACKEND}/socket.io/socket.io.js`;
  s.onload = () => {
    const socket = io(BACKEND, { transports: ["websocket"] });
    socket.on("connect", () => estado(true, "Conectado ao backend"));
    socket.on("disconnect", () => estado(false, "Backend desconectado"));
    socket.on("connect_error", () => estado(false, "Sem conexão com o backend"));
    socket.on("send", (msg) => receber(typeof msg === "string" ? JSON.parse(msg) : msg));
  };
  s.onerror = () => { estado(false, "Backend fora do ar — tentando de novo…"); setTimeout(conectar, 3000); s.remove(); };
  document.head.appendChild(s);
}

// ---------- Modo demonstracao: dados falsos a 10 Hz ----------
function demo() {
  estado(true, "Modo demonstração (dados simulados)");
  let t = 0;
  setInterval(() => receber(gerarDadoFalso((t += 0.1))), 100);
}

DEMO ? demo() : conectar();
