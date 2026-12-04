// =====================================================================================
// MAPA E TRACADO: mapa real (ruas/satelite, online opcional) com o traçado ativo, os
// percursos dos ensaios abertos e a posicao AO VIVO quando o GPS e valido e recente.
// Orientacao ao piloto: so na Fase C (MPC); aqui fica explicitamente indisponivel.
// =====================================================================================
"use strict";

LAV.telas.mapa = (() => {
  let mapa = null, el = null, ultimaPos = null, tPos = 0, versao = -1, marcador = null, rastro = null;
  const IDADE_MAX = 3; // s: GPS mais velho que isso = posicao nao confiavel

  function montar(alvo) {
    el = alvo;
    const ss = LAV.sessoes.lista.filter((s) => s.canais.lat && s.canais.long);
    const t = LAV.armazem.ativo("tracado");
    el.innerHTML = `<h1>Mapa e Traçado</h1>
      <p class="sub">Fundo de ruas/satélite precisa de internet; sem ela, traçado e percursos aparecem sobre fundo liso.
      Traçados se criam em <a href="#/caracterizacao/tracado">Caracterização → Traçado</a>.</p>
      <div class="mapa-layout">
        <div id="mapa" class="mapa-grande"></div>
        <div>
          <div class="cartao"><b>GPS ao vivo</b><div id="gps" class="pequeno" style="margin-top:6px">—</div></div>
          <div class="cartao" style="margin-top:10px"><b>Orientação ao piloto</b>
            <div class="pequeno fraco" style="margin-top:6px">Indisponível: o MPC consultivo entra na Fase C.
            Quando existir, só aparece com dados válidos e recentes, mostrando origem e confiança.</div></div>
          <div class="cartao pequeno" style="margin-top:10px"><b>Na tela</b><br>
            <span class="ponto-estado" style="background:#ff5722"></span> Traçado: ${LAV.esc(t?.nome || "nenhum")}
            ${t ? `<span class="fraco">(${(t.comprimento / 1000).toFixed(2)} km)</span>` : ""}<br>
            ${ss.map((s) => `<span class="ponto-estado" style="background:${LAV.tema.serie(s.cor)}"></span> ${LAV.esc(s.nome)}`).join("<br>") || '<span class="fraco">nenhum ensaio com GPS aberto</span>'}</div>
          <div id="maviso" class="pequeno" style="color:var(--aviso);margin-top:8px"></div>
        </div></div>`;
    mapa = new LAV.MapaReal(el.querySelector("#mapa"), { aviso: (m) => (el.querySelector("#maviso").textContent = m) });
    mapa.referencias({ trilhas: ss.map((s) => ({ nome: s.nome, cor: s.cor, lat: s.canais.lat, lon: s.canais.long })), tracado: t });
    marcador = null; rastro = null; versao = -1;
  }

  function quadro() {
    if (!mapa) return;
    if (LAV.dados.versao !== versao) {
      versao = LAV.dados.versao;
      const la = LAV.dados.ultimo("lat"), lo = LAV.dados.ultimo("long");
      const valido = la !== null && lo !== null && Math.abs(la) <= 90 && Math.abs(lo) <= 180 && !(la === 0 && lo === 0);
      if (valido && (!ultimaPos || ultimaPos[0] !== la || ultimaPos[1] !== lo)) {
        ultimaPos = [la, lo]; tPos = performance.now();
        if (!marcador) {
          marcador = L.circleMarker(ultimaPos, { radius: 8, color: "#000", weight: 2, fillColor: "#ff5722", fillOpacity: 1 }).addTo(mapa.map);
          rastro = L.polyline([], { color: "#ff5722", weight: 2, dashArray: "4 4" }).addTo(mapa.map);
        }
        marcador.setLatLng(ultimaPos);
        rastro.addLatLng(ultimaPos);
        const pts = rastro.getLatLngs();
        if (pts.length > 600) rastro.setLatLngs(pts.slice(-600)); // so os ultimos ~10 min (antes crescia sem limite)
      }
    }
    const idade = ultimaPos ? (performance.now() - tPos) / 1000 : null;
    if (marcador) marcador.setStyle({ fillOpacity: idade > IDADE_MAX ? 0.25 : 1 });
    const g = el.querySelector("#gps");
    if (g) g.innerHTML = ultimaPos
      ? `${ultimaPos[0].toFixed(6)}, ${ultimaPos[1].toFixed(6)}<br>idade: <b style="color:${idade > IDADE_MAX ? "var(--erro)" : "var(--ok)"}">${idade.toFixed(1)} s</b>
         ${idade > IDADE_MAX ? "<br>posição desatualizada — não usar" : ""}<br><span class="fraco">nº de satélites/HDOP: ainda não chegam ao app</span>`
      : "sem posição válida";
  }

  return { titulo: "Mapa e Traçado", icone: "mapa", ordem: 2, montar, quadro, desmontar() { mapa?.map.remove(); mapa = null; } };
})();
