// =====================================================================================
// CONEXAO com o backend (Socket.IO, evento "send"), compartilhada por todas as telas.
// Quem quer os dados se inscreve com LAV.conexao.aoReceber(fn).
// Modo demonstracao (?demo=1): gera dados falsos, sem backend.
// =====================================================================================
"use strict";

LAV.conexao = (() => {
  // O nginx do Pi repassa /socket.io para o backend: usa-se o mesmo endereco da pagina
  const BACKEND = location.protocol.startsWith("http") ? location.origin : "http://localhost:8080";
  const DEMO = new URLSearchParams(location.search).has("demo");

  const ouvintesDado = [];
  const ouvintesEstado = [];
  const ouvintesEvento = [];
  // ultimoMs = performance.now() da ultima mensagem; foraDesde = quando a conexao caiu
  const estado = { conectado: false, mensagem: "Conectando…", total: 0, taxa: 0, ultimo: null, ultimoMs: null,
    foraDesde: null, tentativas: 0, erros: 0, jaConectou: false };
  const SEM_DADOS_S = 3;
  let contagemAnterior = 0;
  let socketAtual = null;

  function avisarEstado(conectado, mensagem) {
    estado.conectado = conectado;
    estado.mensagem = mensagem;
    ouvintesEstado.forEach((f) => f(estado));
    ouvintesEvento.forEach((f) => f({ hora: new Date(), texto: mensagem, ok: conectado }));
  }

  const ouvintesBruto = []; // recebem antes; se devolverem true, a mensagem nao vai para LAV.dados
  function receber(dado) {
    estado.total++;
    estado.ultimo = new Date();
    estado.ultimoMs = performance.now();
    // 01/12/2026: Hall com ruido da ignicao (~16,5 km/h falsos parado, 1 pulso por ciclo do motor).
    // Se o ABS traseiro e recente (<= 1 s) e marca < 0,5 km/h, a velocidade Hall vira 0 no painel e no CSV.
    // O valor bruto fica em veloc_hall_bruto (e no JSONL da ponte, que grava o snapshot original do rustfied).
    if (dado && dado.veloc_hall !== undefined) {
      const abs = LAV.vivo?.ultimo?.("abs_v_tras");
      if (abs && Number.isFinite(abs.v) && abs.idade_s <= 1 && abs.v < 0.5) {
        dado.veloc_hall_bruto = dado.veloc_hall;
        dado.veloc_hall = "0.00";
      }
    }
    // 02/12/2026: lotes do rustfied (MAP, freio e IMU/GPS a 50 Hz) viram uma mensagem com o horario de
    // cada amostra (t_epoch_us -> ms). Assim graficos e CSV usam a taxa real, nao os 4 Hz do snapshot.
    // MAP bruto vai em canal proprio (map_kpa_lote); map_kpa segue sendo a media ponderada de 250 ms.
    if (dado && (dado.map_lote || dado.imu_lote || dado.brake_lote)) {
      const am = {}, add = (id, t, v) => { if (v !== null && v !== undefined && Number.isFinite(+v)) (am[id] ||= []).push([t / 1000, +v]); };
      for (const [t, v] of dado.map_lote || []) add("map_kpa_lote", t, v);
      for (const [t, v] of dado.brake_lote || []) add("brake_pressure", t, v);
      const campos = String(dado.imu_lote_campos || "").split(",");
      for (const linha of dado.imu_lote || []) for (let k = 1; k < campos.length; k++) add(campos[k] === "veloc_gps" ? "veloc" : campos[k], linha[0], linha[k]);
      const ts = Object.values(am).flat().map((p) => p[0]);
      if (ts.length) {
        const lote = { fonte: "pi_lote", barramento: "lote", t_ms: Math.max(...ts), amostras: am,
          rotulos: { map_kpa_lote: "MAP (lote 50 Hz, média de 20 ms)" }, unidades: { map_kpa_lote: "kPa" } };
        for (const f of ouvintesBruto) { try { f(lote); } catch (e) { console.error(e); } }
      }
    }
    let tratado = false; // todos os ouvintes brutos veem a mensagem; se algum tratar, nao vai para LAV.dados
    for (const f of ouvintesBruto) {
      try { if (f(dado)) tratado = true; } catch (e) { console.error(e); }
    }
    if (tratado) return;
    for (const f of ouvintesDado) {
      try { f(dado); } catch (e) { console.error(e); }
    }
  }

  // texto curto do estado (usado no menu): distingue sem conexao, conectado sem dados e ok
  function resumo(agoraMs = performance.now()) {
    if (injetor) return `${injetor.nome} (simulado)` + (estado.ignoradas ? ` · ${estado.ignoradas} reais ignoradas` : "");
    if (!estado.conectado) return estado.mensagem;
    const idade = estado.ultimoMs === null ? null : (agoraMs - estado.ultimoMs) / 1000;
    if (idade === null) return `${estado.mensagem} · aguardando dados`;
    if (idade > SEM_DADOS_S) return `${estado.mensagem} · sem dados há ${idade.toFixed(0)} s`;
    return estado.mensagem;
  }

  // mensagem do backend: string JSON ou objeto; JSON quebrado conta erro e nao derruba a tela
  // INJETOR (replay / simulador de falhas): enquanto ativo, o app mostra SO o que ele injeta,
  // marcado como simulado (LAV.conexao.DEMO fica true). Mensagens reais do socket nao sao
  // misturadas: sao contadas em estado.ignoradas. Nada e enviado ao backend nem gravado.
  let injetor = null; // { nome }
  function definirInjetor(nome) {
    injetor = nome ? { nome } : null;
    estado.ignoradas = 0;
    avisarEstado(estado.conectado, estado.mensagem);
  }
  function injetar(dado) {
    if (!injetor) return false;
    if (dado && typeof dado === "object") receber(dado);
    return true;
  }

  function receberDoSocket(msg) {
    if (injetor) { estado.ignoradas = (estado.ignoradas || 0) + 1; return; }
    let m = msg;
    if (typeof msg === "string") {
      try { m = JSON.parse(msg); } catch { estado.erros++; return; }
    }
    if (m && typeof m === "object") receber(m); else estado.erros++;
  }

  setInterval(() => {
    estado.taxa = estado.total - contagemAnterior;
    contagemAnterior = estado.total;
    ouvintesEstado.forEach((f) => f(estado));
  }, 1000);

  function caiu(texto) {
    estado.foraDesde ??= performance.now();
    avisarEstado(false, texto);
  }

  function conectar() {
    // O proprio backend serve o cliente Socket.IO: funciona sem internet
    const s = document.createElement("script");
    s.src = `${BACKEND}/socket.io/socket.io.js`;
    s.onload = () => {
      const socket = io(BACKEND, { transports: ["websocket"] });
      socketAtual = socket;
      socket.on("connect", () => {
        const fora = estado.foraDesde === null ? null : (performance.now() - estado.foraDesde) / 1000;
        estado.foraDesde = null; estado.tentativas = 0;
        avisarEstado(true, estado.jaConectou && fora !== null ? `Reconectado ao backend (ficou ${fora.toFixed(0)} s fora)` : "Conectado ao backend");
        estado.jaConectou = true;
      });
      socket.on("disconnect", (motivo) => caiu(`Conexão com o backend perdida (${motivo || "sem motivo"}) — reconectando…`));
      socket.on("connect_error", () => { estado.tentativas++; caiu(`Sem conexão com o backend em ${BACKEND} — tentativa ${estado.tentativas}`); });
      socket.on("send", receberDoSocket);
    };
    s.onerror = () => {
      s.remove();
      estado.tentativas++;
      // o script do Socket.IO nem carregou: servidor/nginx/tunel fora do ar
      // espera crescente (3, 6, 12, 24, 30 s...) para nao inundar a rede e o console
      const espera = Math.min(30, 3 * 2 ** (estado.tentativas - 1));
      caiu(`Backend inacessível em ${BACKEND} (servidor ou túnel fora do ar) — tentativa ${estado.tentativas}, nova em ${espera} s`);
      setTimeout(conectar, espera * 1000);
    };
    document.head.appendChild(s);
  }

  function iniciar() {
    if (DEMO) {
      avisarEstado(true, "Modo demonstração (dados simulados)");
      let t = 0, id = 0;
      setInterval(() => receber(gerarDadoFalso((t += 0.1), id++)), 100);
      if (typeof gerarCanFalso === "function") { let tc = 0; setInterval(() => { for (const m of gerarCanFalso((tc += 0.1))) receber(m); }, 100); }
    } else {
      conectar();
    }
  }

  // envia pelo mesmo evento "send" (o backend repassa a todos; a ponte do ESP32 escuta)
  function enviar(obj) {
    if (socketAtual?.connected) { socketAtual.emit("send", obj); return true; }
    return false;
  }

  return {
    BACKEND, estado, iniciar, enviar, resumo, SEM_DADOS_S,
    // DEMO = "o que aparece e simulado": modo ?demo=1 OU replay/falhas injetando
    get DEMO() { return DEMO || !!injetor; },
    get injetor() { return injetor; },
    definirInjetor, injetar,
    __receberTeste: receber, // usado pelos testes (tests/js)
    aoReceberBruto: (f) => ouvintesBruto.push(f),
    aoReceber: (f) => ouvintesDado.push(f),
    aoMudarEstado: (f) => ouvintesEstado.push(f),
    aoEvento: (f) => ouvintesEvento.push(f),
  };
})();
