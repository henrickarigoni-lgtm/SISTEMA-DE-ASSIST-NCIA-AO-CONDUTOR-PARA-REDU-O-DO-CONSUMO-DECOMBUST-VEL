#!/usr/bin/env python3
"""Gera os WAV das frases e pedacos (audio/frases/frases.json) e atualiza o indice.

    python tools/gerar_frases.py                    # voz padrao do frases.json (Piper cadu)
    python tools/gerar_frases.py --so freio_quente,sobe_4    # regera so esses ids
    python tools/gerar_frases.py --variantes freio_quente    # 4 versoes p/ escolher (pasta _variantes/)
    python tools/gerar_frases.py --so-indice        # so reescreve o indice (ex.: depois de gravar minha_voz/)
    python tools/gerar_frases.py --espeak           # tambem gera as vozes eSpeak (reserva)
    python tools/gerar_frases.py --voz faber        # gera outra voz Piper (mesma pronuncia e ajustes)
    python tools/gerar_frases.py --testar freie_em "Frêi-i em|~Freie, em"   # grafias candidatas (~ = encurta pausas)

CORRIGIR PRONUNCIA: em frases.json, "pronuncia": { "<id>": "texto escrito do jeito que deve SOAR" }.
O texto mostrado na tela continua o de "frases"/"pecas"; so o audio usa a pronuncia.
Ajustes da voz em frases.json -> "voz": length_scale (velocidade), noise_scale (variacao), noise_w (ritmo).

Windows: Piper em C:/Project_tcc/ferramentas/piper; Pi: ~/lav-voz. eSpeak: espeak-ng no PATH ou Program Files.
"""
import argparse, json, os, shutil, subprocess, sys

AQUI = os.path.dirname(os.path.abspath(__file__))
BASE = os.path.join(os.path.dirname(AQUI), "audio", "frases")
VOZES_ESPEAK = {"espeak_masc": ("pt-br", "eSpeak NG masculina"), "espeak_fem": ("pt-br+f3", "eSpeak NG feminina")}
ROTULOS = {"minha_voz": "Minha voz (gravada)",
           "piper_faber": "Piper faber (pt-BR, CC0)", "piper_cadu": "Piper cadu (pt-BR, CC0)",
           "piper_jeff": "Piper jeff (pt-BR, CC0)", "piper_edresson": "Piper edresson (pt-BR, CC BY 4.0, qualidade baixa)"}
PIPER_EXE = [shutil.which("piper"), "C:/Project_tcc/ferramentas/piper/piper/piper.exe", os.path.expanduser("~/lav-voz/piper/piper")]
PASTAS_VOZES = ["C:/Project_tcc/ferramentas/piper/vozes", os.path.expanduser("~/lav-voz/vozes")]


def achar(lista, nome):
    c = next((x for x in lista if x and os.path.exists(x)), None)
    if not c:
        sys.exit(f"ERRO: {nome} nao encontrado")
    return c


def modelo(voz):
    m = next((os.path.join(d, f) for d in PASTAS_VOZES if os.path.isdir(d) for f in sorted(os.listdir(d))
              if f.startswith(f"pt_BR-{voz}-") and f.endswith(".onnx")), None)
    if not m:
        sys.exit(f"ERRO: modelo pt_BR-{voz}-*.onnx nao encontrado em {PASTAS_VOZES}")
    return m


def piper(exe, mod, texto, saida, cfg, ruido=None):
    args = [exe, "-q", "--model", mod, "--output_file", saida,
            "--length_scale", str(cfg.get("length_scale", 1.0)),
            "--noise_scale", str(ruido if ruido is not None else cfg.get("noise_scale", 0.667)),
            "--noise_w", str(cfg.get("noise_w", 0.8))]
    subprocess.run(args, input=texto.encode("utf-8"), check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def compactar_pausas(arq, max_s=0.06, lim=0.015):
    """Encurta silencios INTERNOS (ex.: a pausa que a virgula cria) para no maximo max_s.
    Mantem a pronuncia que a virgula corrigiu, sem o 'travamento' no meio da frase."""
    import wave
    import numpy as np
    with wave.open(arq, "rb") as w:
        par = w.getparams(); x = np.frombuffer(w.readframes(par.nframes), dtype=np.int16)
    sr = par.framerate; jan = int(0.01 * sr)
    n = len(x) // jan
    energia = np.abs(x[: n * jan].reshape(n, jan)).max(axis=1) / 32768.0
    som = np.where(energia > lim)[0]
    if len(som) < 2:
        return
    ini, fim = som[0], som[-1] + 1
    blocos, k, maxj = [], ini, max(1, int(max_s / 0.01))
    while k < fim:  # percorre por janelas, encurtando trechos de silencio
        if energia[k] > lim:
            blocos.append(x[k * jan:(k + 1) * jan]); k += 1
        else:
            j = k
            while j < fim and energia[j] <= lim:
                j += 1
            blocos.append(x[k * jan:(k + min(j - k, maxj)) * jan]); k = j
    y = np.concatenate([x[: ini * jan]] + blocos + [x[fim * jan:]])
    with wave.open(arq, "wb") as w:
        w.setparams(par); w.writeframes(y.astype(np.int16).tobytes())


UN = ["zero", "um", "dois", "três", "quatro", "cinco", "seis", "sete", "oito", "nove", "dez", "onze", "doze", "treze",
      "quatorze", "quinze", "dezesseis", "dezessete", "dezoito", "dezenove"]
DZ = {20: "vinte", 30: "trinta", 40: "quarenta", 50: "cinquenta", 60: "sessenta", 70: "setenta", 80: "oitenta", 90: "noventa"}


def extenso(n):  # igual a LAV.orientacao.numeroTexto
    if n < 20: return UN[n]
    if n < 100: return DZ[n - n % 10] + (f" e {UN[n % 10]}" if n % 10 else "")
    if n == 100: return "cem"
    if n < 200: return "cento e " + extenso(n - 100)
    return "duzentos" + (f" e {extenso(n - 200)}" if n > 200 else "")


def expandir(modelos, campo="texto"):  # {"vel": {"texto": "Velocidade {n}.", de, ate, passo}} -> {"vel_60": "Velocidade sessenta."}
    # campo="falar": versao para o AUDIO (pronuncia corrigida), se o modelo tiver
    return {f"{k}_{n}": m.get(campo, m["texto"]).format(n=extenso(n)) for k, m in modelos.items() for n in range(m["de"], m["ate"] + 1, m["passo"])}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--so", help="ids separados por virgula")
    ap.add_argument("--variantes", help="ids: gera 4 versoes de cada em audio/frases/_variantes/")
    ap.add_argument("--so-indice", action="store_true")
    ap.add_argument("--espeak", action="store_true")
    ap.add_argument("--voz", help="voz Piper (padrao: a do frases.json)")
    ap.add_argument("--testar", nargs=2, metavar=("ID", "GRAFIAS"), help="gera candidatas separadas por | em _variantes/")
    a = ap.parse_args()
    cat = json.load(open(os.path.join(BASE, "frases.json"), encoding="utf-8"))
    textos = {**cat["frases"], **cat.get("pecas", {}), **expandir(cat.get("modelos", {}))}
    falar = {k: cat.get("pronuncia", {}).get(k, v) for k, v in textos.items()}
    falar.update(expandir(cat.get("modelos", {}), "falar"))
    vcfg = dict(cat.get("voz", {"piper": "cadu"}))
    if a.voz:
        vcfg["piper"] = a.voz
    alvo = [x.strip() for x in a.so.split(",")] if a.so else list(textos)
    for x in alvo:
        if x not in textos:
            sys.exit(f"ERRO: id desconhecido: {x}")

    if a.testar:
        exe, mod = achar(PIPER_EXE, "piper"), modelo(vcfg["piper"])
        d = os.path.join(BASE, "_variantes"); os.makedirs(d, exist_ok=True)
        for k, g in enumerate(a.testar[1].split("|")):
            g = g.strip(); arq = os.path.join(d, f"{a.testar[0]}_{vcfg['piper']}_g{k + 1}.wav")
            piper(exe, mod, g.lstrip("~"), arq, vcfg)
            if g.startswith("~"):  # "~texto" = gera e encurta as pausas internas
                compactar_pausas(arq)
            print(f"g{k + 1}: {g!r}")
        return

    if a.variantes:
        exe, mod = achar(PIPER_EXE, "piper"), modelo(vcfg["piper"])
        d = os.path.join(BASE, "_variantes"); os.makedirs(d, exist_ok=True)
        for fid in a.variantes.split(","):
            for k, ruido in enumerate([0.333, 0.5, 0.667, 0.8]):  # menos variacao = mais estavel
                piper(exe, mod, falar[fid], os.path.join(d, f"{fid}_v{k + 1}.wav"), vcfg, ruido)
                print(f"{fid}_v{k + 1}.wav  (noise_scale {ruido})  texto falado: {falar[fid]!r}")
        return

    if not a.so_indice:
        exe, mod = achar(PIPER_EXE, "piper"), modelo(vcfg["piper"])
        d = os.path.join(BASE, f"piper_{vcfg['piper']}"); os.makedirs(d, exist_ok=True)
        print(f"piper {vcfg['piper']}: {os.path.basename(mod)}  {len(alvo)} arquivo(s)")
        import fnmatch
        compactar = cat.get("compactar", [])
        for fid in alvo:
            piper(exe, mod, falar[fid], os.path.join(d, f"{fid}.wav"), vcfg)
            if any(fnmatch.fnmatch(fid, padrao) for padrao in compactar):
                compactar_pausas(os.path.join(d, f"{fid}.wav"))
        if a.espeak:
            esp = achar([shutil.which("espeak-ng"), r"C:\Program Files\eSpeak NG\espeak-ng.exe"], "espeak-ng")
            for pasta, (voz, _) in VOZES_ESPEAK.items():
                os.makedirs(os.path.join(BASE, pasta), exist_ok=True)
                for fid in alvo:
                    subprocess.run([esp, "-v", voz, "-s", "155", "-w", os.path.join(BASE, pasta, f"{fid}.wav"), falar[fid]], check=True)

    indice = {"frases": cat["frases"], "pecas": cat.get("pecas", {}), "inteiras": expandir(cat.get("modelos", {})), "vozes": {}}
    for pasta in sorted(os.listdir(BASE)):
        d = os.path.join(BASE, pasta)
        if not os.path.isdir(d) or pasta.startswith("_"):
            continue
        tem = sorted(f[:-4] for f in os.listdir(d) if f.endswith(".wav") and f[:-4] in textos)
        if tem:
            rot = VOZES_ESPEAK.get(pasta, (None, ROTULOS.get(pasta, pasta)))[1]
            indice["vozes"][pasta] = {"rotulo": rot, "frases": tem}
    with open(os.path.join(BASE, "indice.json"), "w", encoding="utf-8", newline=chr(10)) as f:  # LF tambem no Windows
        json.dump(indice, f, ensure_ascii=False, indent=1)
    for v, i in indice["vozes"].items():
        falta = [f for f in textos if f not in i["frases"]]
        print(f"{v}: {len(i['frases'])}/{len(textos)}" + (f" (faltam: {', '.join(falta)})" if falta else ""))


if __name__ == "__main__":
    main()
