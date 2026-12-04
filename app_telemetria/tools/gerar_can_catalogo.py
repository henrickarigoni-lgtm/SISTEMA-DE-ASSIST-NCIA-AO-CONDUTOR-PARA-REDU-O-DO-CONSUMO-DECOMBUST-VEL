#!/usr/bin/env python3
"""Gera js/can_catalogo.js a partir de C:/Project_tcc/g310_sinais_equacoes.csv (mesma tabela
que alimenta decod_logger.c do ESP32) + o que os relatorios 007/008/015 confirmaram no fio.

Uso:  python tools/gerar_can_catalogo.py ../../g310_sinais_equacoes.csv > js/can_catalogo_dids.js
"""
import csv, json, sys

ORIGEM = sys.argv[1] if len(sys.argv) > 1 else "../../g310_sinais_equacoes.csv"
rows = list(csv.DictReader(open(ORIGEM, encoding="utf-8")))

# DIDs que responderam COM DADO no sweep do Relatorio 007 (DME: faixa 0x64xx; KOMBI: lista 4.1)
def estado(ecu, did):
    if ecu == "DME" and did.startswith("64"):
        return "responde"          # sweep Rel. 007: 0x64xx com dado real
    if ecu == "DME" and did.startswith("62"):
        return "nao_confirmado"    # tabela MotoScan; no fio o OBDLink pede 0x64xx
    return "nao_confirmado"

saida = []
for r in rows:
    t = r["tabela"]
    ecu = "ABS" if t.startswith("ABS_") else "DME"
    def num(x, padrao):
        try:
            return float(x)
        except ValueError:
            return padrao
    saida.append([
        r["DID_hex"].upper(), ecu, t, r["sinal_original"], r["sinal_pt"],
        int(r["byte_offset"] or 0), int(r["tamanho"] or 1),
        1 if r["tipo"].startswith("signed") else 0,
        num(r["Factor1"], 1.0), num(r["Factor2"], 1.0), num(r["Offset"], 0.0),
        estado(ecu, r["DID_hex"].upper()),
    ])

print("// GERADO por tools/gerar_can_catalogo.py a partir de g310_sinais_equacoes.csv. Nao editar a mao.")
print("// [did, ecu, tabela, sinal, sinal_pt, offset, tamanho, comSinal, f1, f2, offset_valor, estado]")
print("// valor = bruto * f1 / f2 + offset_valor")
print("LAV.CAN_DIDS = " + json.dumps(saida, ensure_ascii=False, separators=(",", ":")) + ";")
