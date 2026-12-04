#!/usr/bin/env python3
"""Monta o PACOTE da Fase A numa pasta local (NAO publica em lugar nenhum).

    python tools/empacotar.py --saida <pasta_vazia_ou_inexistente>

- copia o app (sem .git, docs, tools, tests)
- copia os CSV de exemplo de ../codigo_lucas/lavisualizar para exemplos/
- escreve exemplos/indice.json com os nomes locais
- confere: arquivos esperados presentes, tamanhos iguais aos de origem, indice coerente
Recusa escrever numa pasta que ja tenha conteudo (nao sobrescreve nada).
"""
import argparse, json, os, shutil, sys

AQUI = os.path.dirname(os.path.abspath(__file__))
APP = os.path.dirname(AQUI)
ORIGEM_CSV = os.path.normpath(os.path.join(APP, "..", "codigo_lucas", "lavisualizar"))
EXEMPLOS = ["dados15.csv", "TESTEOITO_FUNFANDO.csv"]
FORA = {".git", "docs", "tools", "tests", "dist", "__pycache__"}
ESPERADOS = ["index.html", "versao.json", "js/versao.js", "classico.html", "css/app.css", "vendor/leaflet/leaflet.js", "vendor/leaflet/leaflet.css",
             "vendor/leaflet/images/layers.png", "vendor/leaflet/images/layers-2x.png", "vendor/leaflet/images/marker-icon.png",
             "js/app.js", "js/canais_vivo.js", "js/can_catalogo_dids.js", "js/mapa_real.js", "js/tracados_referencia.js",
             "audio/frases/indice.json", "audio/frases/frases.json", "audio/frases/piper_cadu/sobe_4.wav",
             "pi/ponte_esp32.py", "pi/abrir_fase_a.sh", "exemplos/indice.json"] + [f"exemplos/{f}" for f in EXEMPLOS]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--saida", required=True)
    a = ap.parse_args()
    dest = os.path.abspath(a.saida)
    if os.path.exists(dest) and os.listdir(dest):
        sys.exit(f"ERRO: {dest} ja tem conteudo; escolha uma pasta vazia (nada foi alterado)")
    os.makedirs(dest, exist_ok=True)
    for nome in os.listdir(APP):
        if nome in FORA:
            continue
        o, d = os.path.join(APP, nome), os.path.join(dest, nome)
        if nome == "exemplos":
            continue  # recriado abaixo com os CSV reais
        shutil.copytree(o, d, ignore=shutil.ignore_patterns("__pycache__")) if os.path.isdir(o) else shutil.copy2(o, d)
    os.makedirs(os.path.join(dest, "exemplos"), exist_ok=True)
    indice = []
    for f in EXEMPLOS:
        o = os.path.join(ORIGEM_CSV, f)
        if not os.path.exists(o):
            print(f"AVISO: exemplo ausente na origem: {o}")
            continue
        shutil.copy2(o, os.path.join(dest, "exemplos", f))
        indice.append({"nome": f, "url": f"exemplos/{f}", "bytes": os.path.getsize(o)})
    json.dump({"exemplos": indice}, open(os.path.join(dest, "exemplos", "indice.json"), "w"), indent=1)
    # versao do pacote: commit atual (+ "-alterado" se houver mudanca nao commitada) e data
    import subprocess, datetime
    def git(*a):
        return subprocess.run(["git", *a], cwd=APP, capture_output=True, text=True).stdout.strip()
    commit = git("rev-parse", "--short", "HEAD") or "sem-git"
    sujo = "-alterado" if git("status", "--porcelain") else ""
    versao = f"{commit}{sujo} {datetime.datetime.now():%Y-%m-%d %H:%M}"
    json.dump({"versao": versao, "commit": commit, "gerado": datetime.datetime.now().isoformat(timespec="seconds")},
              open(os.path.join(dest, "versao.json"), "w"), indent=1)
    falta = [e for e in ESPERADOS if not os.path.exists(os.path.join(dest, e))]
    difere = [i["nome"] for i in indice if os.path.getsize(os.path.join(dest, "exemplos", i["nome"])) != i["bytes"]]
    print(json.dumps({"saida": dest, "versao": versao, "exemplos": indice, "faltando": falta, "tamanho_diferente": difere}, indent=1))
    sys.exit(1 if falta or difere else 0)


if __name__ == "__main__":
    main()
