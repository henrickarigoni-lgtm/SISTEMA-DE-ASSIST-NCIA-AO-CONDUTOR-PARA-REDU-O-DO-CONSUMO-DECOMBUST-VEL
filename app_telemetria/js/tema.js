// =====================================================================================
// TEMA: fundo escuro (padrao) ou claro. O CSS troca pelas variaveis em [data-tema="claro"];
// aqui ficam as cores que os canvas (graficos, mapa offline) usam e a PALETA DAS SERIES.
//
// Paleta das series: 8 matizes em ORDEM FIXA (azul, laranja, agua, amarelo, magenta, verde,
// violeta, vermelho), um passo para cada tema. Conferida com o validador de paleta (faixa de
// luminosidade, croma minimo, separacao para daltonismo entre vizinhos, contraste com o fundo):
// passa nos dois temas; no claro, agua/amarelo/magenta ficam abaixo de 3:1 no fundo, por isso
// todo grafico tem legenda e a tabela de registros. A saida do validador esta em
// docs/REVISAO_2026-11.md.
//
// Uma serie guarda a POSICAO na paleta (0 a 7), nao a cor: LAV.tema.serie(posicao) devolve a
// cor do tema atual. Cores antigas em hexadecimal continuam aceitas (LEGADO).
// O <head> do index.html aplica o tema salvo antes de desenhar, para nao piscar.
// =====================================================================================
"use strict";

LAV.tema = (() => {
  const SERIES = {
    escuro: ["#3987e5", "#d95926", "#199e70", "#c98500", "#d55181", "#0ca30c", "#9085e9", "#e66767"],
    claro: ["#2a78d6", "#eb6834", "#1baf7a", "#eda100", "#e87ba4", "#008300", "#6250d6", "#e34948"],
  };
  const CANVAS = {
    escuro: { fundo: "#1a1a19", plano: "#0d0d0d", grade: "#2c2c2a", eixo: "#383835", texto: "#c3c2b7", mudo: "#898781", forte: "#f0efec",
      legenda: "#c3c2b7", vazio: "#898781", cursor: "rgba(240,239,236,0.55)", caixa: "rgba(13,13,13,0.95)", caixaBorda: "rgba(255,255,255,0.12)",
      caixaTexto: "#f0efec", destaque: "#f0efec", contorno: "#1a1a19", tracadoFundo: "rgba(240,239,236,0.16)", acento: "#f2682a",
      selecao: "rgba(242,104,42,0.16)", faixa: "rgba(240,239,236,0.05)" },
    claro: { fundo: "#fcfcfb", plano: "#f9f9f7", grade: "#e1e0d9", eixo: "#c3c2b7", texto: "#52514e", mudo: "#898781", forte: "#0b0b0b",
      legenda: "#52514e", vazio: "#898781", cursor: "rgba(11,11,11,0.55)", caixa: "rgba(255,255,255,0.97)", caixaBorda: "rgba(11,11,11,0.14)",
      caixaTexto: "#0b0b0b", destaque: "#0b0b0b", contorno: "#fcfcfb", tracadoFundo: "rgba(11,11,11,0.14)", acento: "#d9531c",
      selecao: "rgba(217,83,28,0.14)", faixa: "rgba(11,11,11,0.04)" },
  };
  // cores antigas (paletas em hexadecimal das versoes anteriores) -> posicao na paleta nova
  const LEGADO = { "#2196f3": 0, "#ff8a65": 1, "#ff5722": 1, "#69f0ae": 2, "#4dd0e1": 2, "#ffeb3b": 3, "#f06292": 4, "#aed581": 5, "#ce93d8": 6, "#ef5350": 7 };
  let atual = document.documentElement.dataset.tema === "claro" ? "claro" : "escuro";

  const aplicar = (t) => {
    atual = t === "claro" ? "claro" : "escuro";
    document.documentElement.dataset.tema = atual;
    LAV.prefs.salvar("tema", atual);
  };
  function serie(cor) {
    if (typeof cor === "number") return SERIES[atual][((Math.round(cor) % 8) + 8) % 8];
    if (!cor) return CANVAS[atual].forte;
    const k = String(cor).toLowerCase();
    if (k in LEGADO) return SERIES[atual][LEGADO[k]];
    if (k === "#fff" || k === "#ffffff") return CANVAS[atual].forte;
    return cor;
  }
  return {
    get atual() { return atual; },
    N_SERIES: 8,
    SERIES,
    c: (nome) => CANVAS[atual][nome],
    serie,
    alternar() { aplicar(atual === "claro" ? "escuro" : "claro"); },
    aplicar,
  };
})();
