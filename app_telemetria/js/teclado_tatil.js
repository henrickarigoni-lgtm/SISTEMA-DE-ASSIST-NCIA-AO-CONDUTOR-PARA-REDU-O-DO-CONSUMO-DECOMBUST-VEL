// Teclado na tela para a touchscreen da Raspberry Pi. Abre ao focar um campo editavel.
(() => {
  "use strict";

  const seletor = 'input:not([type]),input[type="text"],input[type="search"],input[type="number"],input[type="email"],input[type="url"],input[type="tel"],input[type="password"],textarea';
  let campo = null, maiuscula = false, simbolos = false, rascunhoNumero = "";
  const painel = document.createElement("section");
  painel.id = "lav-teclado";
  painel.className = "lav-teclado";
  painel.hidden = true;
  painel.setAttribute("role", "group");
  painel.setAttribute("aria-label", "Teclado na tela");
  painel.innerHTML = '<div class="lav-teclado-topo"><strong id="lav-teclado-titulo">Teclado na tela</strong><button type="button" data-k="ocultar" aria-label="Ocultar teclado">Ocultar&nbsp;⌄</button></div><div id="lav-teclado-teclas"></div>';
  document.body.appendChild(painel);
  const teclas = painel.querySelector("#lav-teclado-teclas");

  function editavel(el) {
    if (!(el instanceof HTMLInputElement || el instanceof HTMLTextAreaElement)) return false;
    if (el.disabled || el.readOnly || el.dataset.semTeclado !== undefined || el.closest("#lav-teclado")) return false;
    return el.matches(seletor);
  }

  function escaparHtml(valor) {
    return String(valor).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);
  }

  function tecla(rotulo, valor, extra = "") {
    const acao = valor === "Backspace" ? "apagar" : valor === "Enter" ? "enter" : valor === "Shift" ? "shift" : valor === "Symbols" ? "simbolos" : valor === "Clear" ? "clear" : "inserir";
    const label = valor === " " ? "Espaço" : valor === "Backspace" ? "Apagar caractere" : valor === "Enter" ? "Concluir" : valor === "Shift" ? "Alternar maiúsculas" : valor === "Symbols" ? "Alternar símbolos" : valor === "Clear" ? "Limpar campo" : rotulo;
    return `<button type="button" class="lav-teclado-tecla ${extra}" data-k="${acao}" data-v="${escaparHtml(valor)}" aria-label="${escaparHtml(label)}" tabindex="0">${escaparHtml(rotulo)}</button>`;
  }

  function linha(itens, classe = "") {
    return `<div class="lav-teclado-linha ${classe}">${itens.join("")}</div>`;
  }

  function desenhar() {
    if (!campo) return;
    const numerico = campo.type === "number" || campo.type === "tel";
    if (numerico) {
      const v = ["1", "2", "3", "Backspace", "4", "5", "6", "-", "7", "8", "9", ".", "Limpar", "0", ",", "Enter"];
      teclas.innerHTML = linha(v.map((k) => tecla(k === "Backspace" ? "⌫" : k, k === "Limpar" ? "Clear" : k, k === "Enter" ? "lav-teclado-enter" : "")), "lav-teclado-numerico");
      return;
    }
    if (simbolos) {
      const r1 = ["á", "é", "í", "ó", "ú", "ç", "@", "#", "$", "%"];
      const r2 = ["&", "*", "(", ")", "_", "-", "+", "/", ":", ";"];
      const r3 = ["Symbols", "?", "!", "'", '"', ",", ".", "Backspace", "Enter"];
      teclas.innerHTML = linha(r1.map((k) => tecla(k, k))) + linha(r2.map((k) => tecla(k, k))) + linha(r3.map((k) => tecla(k === "Symbols" ? "ABC" : k === "Backspace" ? "⌫" : k === "Enter" ? "↵" : k, k, k === "Enter" ? "lav-teclado-enter" : "")), "lav-teclado-rodape");
      return;
    }
    const r1 = "1234567890".split("");
    const r2 = "qwertyuiop".split("");
    const r3 = "asdfghjklç".split("");
    const r4 = ["Shift", ..."zxcvbnm".split(""), "Backspace"];
    const r5 = ["Symbols", "@", ",", " ", ".", "Enter"];
    teclas.innerHTML = linha(r1.map((k) => tecla(k, k)))
      + linha(r2.map((k) => tecla(maiuscula ? k.toUpperCase() : k, maiuscula ? k.toUpperCase() : k)))
      + linha(r3.map((k) => tecla(maiuscula ? k.toUpperCase() : k, maiuscula ? k.toUpperCase() : k)))
      + linha(r4.map((k) => tecla(k === "Shift" ? (maiuscula ? "⇧" : "⬆") : k === "Backspace" ? "⌫" : maiuscula ? k.toUpperCase() : k, k, k === "Shift" ? "lav-teclado-aux" : "")), "lav-teclado-auxiliares")
      + linha(r5.map((k) => tecla(k === "Symbols" ? "?123" : k === " " ? "Espaço" : k === "Enter" ? "↵" : k, k, k === " " ? "lav-teclado-espaco" : k === "Enter" ? "lav-teclado-enter" : "")), "lav-teclado-rodape");
  }

  function ajustarPosicao() {
    const menu = document.getElementById("menu");
    if (menu) document.documentElement.style.setProperty("--lav-menu-largura", `${menu.getBoundingClientRect().width}px`);
  }

  function trazerCampoParaVista() {
    if (!campo || painel.hidden) return;
    const limite = painel.getBoundingClientRect().top - 10;
    if (campo.getBoundingClientRect().bottom > limite) {
      const suave = !window.matchMedia("(prefers-reduced-motion: reduce)").matches;
      campo.scrollIntoView({ block: "start", behavior: suave ? "smooth" : "auto" });
    }
  }

  function restaurarInputmode(el) {
    if (!el?.dataset.lavInputmodeGuardado) return;
    if (el.dataset.lavInputmodeTinha === "1") el.setAttribute("inputmode", el.dataset.lavInputmodeOriginal);
    else el.removeAttribute("inputmode");
    delete el.dataset.lavInputmodeGuardado;
    delete el.dataset.lavInputmodeTinha;
    delete el.dataset.lavInputmodeOriginal;
  }

  function abrir(el) {
    if (campo && campo !== el) restaurarInputmode(campo);
    campo = el;
    maiuscula = false;
    simbolos = false;
    rascunhoNumero = el.type === "number" ? el.value : "";
    if (!el.dataset.lavInputmodeGuardado) {
      el.dataset.lavInputmodeGuardado = "1";
      el.dataset.lavInputmodeTinha = el.hasAttribute("inputmode") ? "1" : "0";
      el.dataset.lavInputmodeOriginal = el.getAttribute("inputmode") || "";
    }
    el.setAttribute("inputmode", "none"); // usa o teclado do app, sem abrir um segundo teclado do sistema
    const rotulo = el.getAttribute("aria-label") || el.getAttribute("placeholder") || el.name || "Campo selecionado";
    painel.querySelector("#lav-teclado-titulo").textContent = `Teclado · ${rotulo}`;
    desenhar();
    painel.hidden = false;
    document.body.classList.add("lav-teclado-aberto");
    ajustarPosicao();
    requestAnimationFrame(trazerCampoParaVista);
  }

  function fechar(desfocar = true) {
    const anterior = campo;
    painel.hidden = true;
    document.body.classList.remove("lav-teclado-aberto");
    if (anterior) {
      restaurarInputmode(anterior);
      if (desfocar && document.activeElement === anterior) anterior.blur();
    }
    campo = null;
  }

  function emitirInput(el, valor, tipo = "insertText", dado = null) {
    try {
      const ev = new InputEvent("input", { bubbles: true, inputType: tipo, data: dado });
      ev.lavTeclado = true;
      el.dispatchEvent(ev);
    } catch (_) {
      el.dispatchEvent(new Event("input", { bubbles: true }));
    }
  }

  function substituirIntervalo(el, texto, inicio, fim) {
    try { el.setRangeText(texto, inicio, fim, "end"); }
    catch (_) {
      el.value = el.value.slice(0, inicio) + texto + el.value.slice(fim);
      try { el.setSelectionRange(inicio + texto.length, inicio + texto.length); } catch (_) {}
    }
  }

  function aplicarNumerico(acao, valor) {
    if (!campo) return;
    let proximo = rascunhoNumero;
    if (acao === "apagar") proximo = proximo.slice(0, -1);
    else if (acao === "clear") proximo = "";
    else if (valor === "-") proximo = proximo.startsWith("-") ? proximo.slice(1) : `-${proximo}`;
    else if (valor === "." || valor === ",") {
      if (!proximo.includes(".")) proximo += ".";
    } else if (/^\d$/.test(valor)) proximo += valor;
    if (!/^-?(?:\d*(?:\.\d*)?)?$/.test(proximo)) return;
    rascunhoNumero = proximo;
    campo.value = proximo;
    emitirInput(campo, proximo, acao === "apagar" || acao === "clear" ? "deleteContentBackward" : "insertText", valor);
  }

  function inserirTexto(valor, acao) {
    if (!campo) return;
    if (campo.type === "number") return aplicarNumerico(acao, valor);
    if (acao === "apagar") {
      let inicio = campo.value.length, fim = inicio;
      try { inicio = campo.selectionStart; fim = campo.selectionEnd; } catch (_) {}
      if (inicio === fim && inicio > 0) inicio--;
      substituirIntervalo(campo, "", inicio, fim);
      emitirInput(campo, campo.value, "deleteContentBackward", null);
      return;
    }
    let inicio = campo.value.length, fim = inicio;
    try { inicio = campo.selectionStart; fim = campo.selectionEnd; } catch (_) {}
    let texto = valor === " " ? " " : valor;
    if (maiuscula && /^[a-záéíóúç]$/i.test(texto)) texto = texto.toLocaleUpperCase("pt-BR");
    if (campo.maxLength >= 0) texto = texto.slice(0, Math.max(0, campo.maxLength - campo.value.length + (fim - inicio)));
    if (!texto) return;
    substituirIntervalo(campo, texto, inicio, fim);
    emitirInput(campo, campo.value, "insertText", texto);
    if (maiuscula && /^[a-záéíóúç]$/i.test(valor)) {
      maiuscula = false;
      desenhar();
    }
  }

  function ativar(botao) {
    const acao = botao.dataset.k, valor = botao.dataset.v || "";
    if (acao === "ocultar") return fechar();
    if (!campo) return;
    if (acao === "shift") { maiuscula = !maiuscula; desenhar(); return; }
    if (acao === "simbolos") { simbolos = !simbolos; desenhar(); return; }
    if (acao === "apagar") return inserirTexto("Backspace", acao);
    if (acao === "inserir" || acao === "enter") {
      if (acao === "enter") {
        campo.dispatchEvent(new Event("change", { bubbles: true }));
        return fechar();
      }
      return inserirTexto(valor, acao);
    }
    if (acao === "clear") return aplicarNumerico(acao, valor);
  }

  document.addEventListener("focusin", (ev) => {
    if (painel.contains(ev.target)) return;
    if (editavel(ev.target)) abrir(ev.target);
    else if (!painel.hidden) fechar(false);
  });
  document.addEventListener("input", (ev) => {
    if (ev.target === campo && campo?.type === "number" && !ev.lavTeclado) rascunhoNumero = campo.value;
  });
  document.addEventListener("pointerdown", (ev) => {
    if (painel.hidden || painel.contains(ev.target) || editavel(ev.target)) return;
    fechar();
  }, true);
  document.addEventListener("keydown", (ev) => {
    if (painel.hidden) return;
    if (ev.key === "Escape") { ev.preventDefault(); fechar(); }
    else if (ev.key === "Enter" && ev.target === campo) fechar();
  });
  painel.addEventListener("pointerdown", (ev) => {
    const botao = ev.target.closest("button[data-k]");
    if (!botao) return;
    ev.preventDefault();
    ativar(botao);
  });
  painel.addEventListener("click", (ev) => {
    // Mantem a ativacao por teclado/screen reader sem repetir o toque do ponteiro.
    const botao = ev.target.closest("button[data-k]");
    if (botao && ev.detail === 0) ativar(botao);
  });
  painel.addEventListener("contextmenu", (ev) => ev.preventDefault());

  ajustarPosicao();
  const menu = document.getElementById("menu");
  if (menu && "MutationObserver" in window) new MutationObserver(ajustarPosicao).observe(menu, { attributes: true, attributeFilter: ["class"] });
  if ("MutationObserver" in window) new MutationObserver(() => {
    if (campo && !campo.isConnected) fechar(false); // fecha ao trocar de tela e remover o campo focado
  }).observe(document.body, { childList: true, subtree: true });
  window.addEventListener("resize", ajustarPosicao, { passive: true });
})();
