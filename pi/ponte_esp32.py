#!/usr/bin/env python3
"""
PONTE ESP32 -> backend (Socket.IO) para o app LAV.

Le as linhas de texto que o firmware do ESP32 (codigo_anderson/esp32_g310_sniffer) imprime
na serial e repassa ao backend pelo evento "send", no formato que o app entende:

    { "fonte": "esp32", "barramento": "obd" | "interno" | "analog", "simulado": bool,
      "t_ms": <horario do ESP32>, "canais": {id: valor}, "quadros": {"110": n, ...} }

Linhas reconhecidas (formatos do firmware):
    $S,t_ms,ecu,did,tabela,sinal,valor          csv_out.c   -> UDS (barramento OBD)
    $F,t_ms,can_id,dlc,bytes_hex                csv_out.c   -> quadro cru (barramento escutado)
    $M,t_us,v_sensor,v_5v,p_kpa,p_min,p_max,rpm,rtt          map_channel.c  -> MAP
    $I,ev,t_us,t_baixo_ms,t_alto_ms,periodo_ms,duty_baixo_pct,vmax,vmin,rpm  bico_channel.c

Configuracao vinda do app ({"tipo": "can_config", ...} no evento "send"):
    - salva em ~/.config/lav/can_config.json
    - repassa ao ESP32 como uma linha "#CFG {json}" (o firmware ATUAL ainda nao le comandos;
      quando ler, nada muda aqui)
    - responde {"tipo": "can_config_ok"}
    - no modo --simular, passa a gerar so os DIDs/barramentos pedidos

Uso:
    python3 ponte_esp32.py --porta /dev/ttyUSB0 --baud 115200 --barramento interno
    python3 ponte_esp32.py --porta /dev/ttyAMA5 --baud 1000000 --salvar /home/pi/Log_data/Sessao_20261121_1700/telemetria.jsonl
    # opcionalmente, cria nome unico por inicializacao da ponte:
    python3 ponte_esp32.py --porta /dev/ttyAMA5 --baud 1000000 --salvar-dir /home/pi/Log_data
    python3 ponte_esp32.py --simular              # sem ESP32: gera linhas no formato do firmware
                                                  # e passa pelo MESMO leitor (teste de entrada)
Dados simulados sempre saem com "simulado": true. Esta ponte nao grava nada no banco.
Com --salvar ou --salvar-dir, grava um unico JSONL cronologico com linhas UART cruas do ESP32 e
mensagens de sensores recebidas do rustfied, ambas marcadas pela origem, sequencia e relogios do Pi.
"""
import argparse, json, math, os, random, signal, sys, threading, time
from datetime import datetime

SINAL_PARA_CANAL = {  # igual a LAV.CAN.sinalParaCanal (js/can_catalogo.js)
    "STAT_DREHZAHL_MOTOR_WERT": "rpm_motor", "STAT_TEMPERATUR_MOTOR_WERT": "temp_motor",
    "STAT_TEMPERATUR_ANSAUGLUFT_WERT": "temp_ar", "STAT_TEMPERATUR_OEL_WERT": "temp_oleo",
    "STAT_GETRIEBE_ISTGANG": "marcha", "STAT_FAHRWERTGEBER_ISTWERT_WERT": "punho_acel",
    "STAT_SPANNUNG_BATTERIE_WERT": "tensao_bat", "STAT_EINSPRITZUNG_DAUER_BANK1_WERT": "inj_ecu_ms",
    "STAT_DRUCK_KRAFTSTOFF_WERT": "press_comb", "STAT_GESCHWINDIGKEIT_RAD_VORNE_WERT": "abs_v_diant",
    "STAT_GESCHWINDIGKEIT_RAD_HINTEN_WERT": "abs_v_tras", "STAT_GESCHWINDIGKEIT_FZG_WERT": "abs_v_veic",
}
CFG_ARQ = os.path.expanduser("~/.config/lav/can_config.json")


class GravadorUnificado:
    """Um JSONL por sessao, preservando o evento completo e seu relogio de origem.

    O tempo Unix e o monotonic do Pi ordenam os eventos entre si. O payload conserva
    t_ms do ESP32 ou t_pi_us/Horario do rustfied, sem fundir nem interpolar amostras.
    """

    def __init__(self, caminho):
        self.caminho = os.path.abspath(caminho)
        pasta = os.path.dirname(self.caminho)
        if pasta:
            os.makedirs(pasta, exist_ok=True)
        fd = os.open(self.caminho, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o640)
        self.arquivo = os.fdopen(fd, "w", encoding="utf-8", newline="\n")
        self.lock = threading.Lock()
        self.seq = 0
        self.erro = None
        self.fechado = False
        self._escrever({
            "tipo": "inicio_sessao",
            "formato": "lav-telemetria-jsonl-v1",
            "criado_pi": datetime.now().astimezone().isoformat(timespec="milliseconds"),
        })

    def _escrever(self, registro):
        linha = json.dumps(registro, ensure_ascii=False, allow_nan=False, separators=(",", ":"))
        self.arquivo.write(linha + "\n")
        self.seq += 1
        if self.seq % 64 == 0:
            self.arquivo.flush()

    def registrar(self, origem, tipo, dados):
        with self.lock:
            if self.fechado or self.erro:
                return
            registro = {
                "seq": self.seq,
                "t_pi_epoch_ns": time.time_ns(),
                "t_pi_monotonic_ns": time.monotonic_ns(),
                "origem": origem,
                "tipo": tipo,
                "dados": dados,
            }
            try:
                self._escrever(registro)
            except (OSError, TypeError, ValueError) as e:
                self.erro = str(e)
                print(f"[ERRO] gravacao unificada interrompida em {self.caminho}: {e}", file=sys.stderr, flush=True)
                try:
                    self.arquivo.flush()
                except OSError:
                    pass

    def registrar_linhas(self, linhas):
        """02/12/2026: varias linhas da UART sob UM lock e sem json.dumps do registro inteiro
        (so do texto). Saida identica a registrar("esp32_uart", "linha", texto)."""
        with self.lock:
            if self.fechado or self.erro:
                return
            try:
                partes = []; antes = self.seq
                for texto in linhas:
                    partes.append('{"seq":%d,"t_pi_epoch_ns":%d,"t_pi_monotonic_ns":%d,"origem":"esp32_uart","tipo":"linha","dados":%s}\n'
                                  % (self.seq, time.time_ns(), time.monotonic_ns(), json.dumps(texto, ensure_ascii=False)))
                    self.seq += 1
                self.arquivo.write("".join(partes))
                if self.seq // 64 != antes // 64:
                    self.arquivo.flush()
            except (OSError, TypeError, ValueError) as e:
                self.erro = str(e)
                print(f"[ERRO] gravacao unificada interrompida em {self.caminho}: {e}", file=sys.stderr, flush=True)

    def fechar(self):
        with self.lock:
            if self.fechado:
                return
            self.fechado = True
            try:
                if not self.erro:
                    self._escrever({
                        "tipo": "fim_sessao",
                        "t_pi_epoch_ns": time.time_ns(),
                        "t_pi_monotonic_ns": time.monotonic_ns(),
                    })
                self.arquivo.flush()
            finally:
                self.arquivo.close()


FAIXAS = {  # faixa plausivel (igual a js/canais.js); fora dela o valor SEGUE, mas e contado
    "rpm_motor": (0, 11000), "temp_motor": (-30, 150), "temp_ar": (-30, 100), "temp_oleo": (-30, 160),
    "marcha": (0, 6), "punho_acel": (0, 100), "tensao_bat": (0, 18), "inj_ecu_ms": (0, 30), "acelerador": (0, 100),
    "map_kpa": (10, 110), "bico_largura_ms": (0, 30), "bico_periodo_ms": (5, 2000), "bico_duty_pct": (0, 100),
    "rpm_bico": (0, 11000), "abs_v_diant": (0, 250), "abs_v_tras": (0, 250), "abs_v_veic": (0, 250),
}
_HEX = set("0123456789abcdefABCDEF")


class LinhaInvalida(ValueError):
    pass


def _int(txt, minimo=0, maximo=None):
    if not txt or not txt.strip().lstrip("-").isdigit():
        raise LinhaInvalida(f"inteiro invalido: {txt!r}")
    v = int(txt)
    if v < minimo or (maximo is not None and v > maximo):
        raise LinhaInvalida(f"fora do limite: {v}")
    return v


def _num(txt):
    """float FINITO (rejeita nan, inf, -inf, vazio): nada de JSON nao padrao."""
    try:
        v = float(txt)
    except (TypeError, ValueError):
        raise LinhaInvalida(f"numero invalido: {txt!r}")
    if not math.isfinite(v):
        raise LinhaInvalida(f"numero nao finito: {txt!r}")
    return v


def _hex(txt, minimo, maximo):
    if not txt or not set(txt) <= _HEX or not (minimo <= len(txt) <= maximo):
        raise LinhaInvalida(f"hex invalido: {txt!r}")
    return txt.upper()


class Leitor:
    """Transforma linhas do firmware em lotes por barramento. Guarda TODAS as amostras com o
    horario da ORIGEM (t_ms do ESP32), nao so o ultimo valor."""

    def __init__(self, barramento_quadros):
        self.bq = barramento_quadros  # qual barramento o $F esta escutando
        self.lotes = {}
        self.cont = {"linhas": 0, "ignoradas": 0, "erros": 0, "fora_faixa": 0}
        self.ultimo_erro = ""
        self.trava = threading.Lock()

    def _lote(self, b):
        return self.lotes.setdefault(b, {"amostras": {}, "quadros": {}, "t_ms": None, "rotulos": {}})

    def _amostra(self, l, canal, t_ms, v):
        f = FAIXAS.get(canal)
        if f and not (f[0] <= v <= f[1]):
            self.cont["fora_faixa"] += 1  # nao some: o app mostra marcado como fora da faixa
        l["amostras"].setdefault(canal, []).append([t_ms, round(v, 6)])
        l["t_ms"] = t_ms if l["t_ms"] is None else max(l["t_ms"], t_ms)

    def linha(self, txt):
        txt = txt.strip()
        if not txt.startswith("$"):
            self.cont["ignoradas"] += 1  # log humano do ESP_LOG etc.
            return
        p = txt.split(",")
        with self.trava:
            self.cont["linhas"] += 1
            try:
                if p[0] == "$S":
                    if len(p) != 7:
                        raise LinhaInvalida(f"$S com {len(p)} campos (esperado 7)")
                    t_ms = _int(p[1]); ecu = p[2].strip().upper(); did = _hex(p[3].strip(), 4, 4); sinal = p[5].strip(); v = _num(p[6])
                    if ecu not in ("DME", "ABS", "KOMBI") or not sinal:
                        raise LinhaInvalida(f"ECU/sinal invalido: {ecu!r} {sinal!r}")
                    canal = SINAL_PARA_CANAL.get(sinal) or f"uds_{did.lower()}_{sinal.lower()}"
                    l = self._lote("obd")
                    self._amostra(l, canal, t_ms, v)
                    if canal.startswith("uds_"):
                        l["rotulos"][canal] = f"{ecu} 0x{did} {sinal}"
                elif p[0] == "$F":
                    if len(p) != 5:
                        raise LinhaInvalida(f"$F com {len(p)} campos (esperado 5)")
                    t_ms = _int(p[1])
                    can_id = _hex(p[2].strip(), 1, 8)
                    n_id = int(can_id, 16)
                    if n_id > (0x7FF if len(can_id) <= 3 else 0x1FFFFFFF):
                        raise LinhaInvalida(f"ID CAN fora do limite: {can_id}")
                    dlc = _int(p[3], 0, 8)
                    dados = p[4].strip()
                    if len(dados) != 2 * dlc:
                        raise LinhaInvalida(f"payload com {len(dados) // 2} bytes, DLC diz {dlc}")
                    b = bytes.fromhex(_hex(dados, 0, 16)) if dlc else b""
                    chave = format(n_id, "X")
                    l = self._lote(self.bq)
                    l["quadros"][chave] = l["quadros"].get(chave, 0) + 1
                    l["t_ms"] = t_ms if l["t_ms"] is None else max(l["t_ms"], t_ms)
                    if n_id == 0x110 and dlc == 8:  # DBC g310_bus2: Acelerador = b5 * 0.49505 - 16.337
                        self._amostra(l, "acelerador", t_ms, b[5] * 0.49505 - 16.337)
                elif p[0] == "$M":
                    if len(p) != 9:
                        raise LinhaInvalida(f"$M com {len(p)} campos (esperado 9)")
                    t_ms = _int(p[1]) // 1000
                    v = _num(p[4])  # valida ANTES de criar o lote (senao sobra lote vazio)
                    self._amostra(self._lote("analog"), "map_kpa", t_ms, v)
                elif p[0] == "$I":
                    if len(p) != 10:
                        raise LinhaInvalida(f"$I com {len(p)} campos (esperado 10)")
                    t_ms = _int(p[2]) // 1000
                    tb, per, duty, rpm = _num(p[3]), _num(p[5]), _num(p[6]), _num(p[9])
                    l = self._lote("analog")
                    for canal, v in (("bico_largura_ms", tb), ("bico_periodo_ms", per), ("bico_duty_pct", duty), ("rpm_bico", rpm)):
                        self._amostra(l, canal, t_ms, v)
                else:
                    self.cont["linhas"] -= 1
                    self.cont["ignoradas"] += 1  # $H (cabecalho), $T, $W, ... ainda nao usados
            except (LinhaInvalida, ValueError, IndexError) as e:
                self.cont["erros"] += 1
                self.ultimo_erro = f"{e} <- {txt[:80]}"

    def tirar(self):
        with self.trava:
            lotes, self.lotes = self.lotes, {}
        return lotes


def montar_mensagens(lotes, simulado):
    """Lotes -> mensagens do evento "send". Cada canal leva suas amostras [t_ms_origem, valor];
    "canais" (ultimo valor) fica por compatibilidade. JSON estrito: NaN/Infinity geram erro."""
    msgs = []
    for b, l in lotes.items():
        if not l["amostras"] and not l["quadros"]:
            continue  # nada valido neste barramento
        msg = {"fonte": "esp32", "barramento": b, "simulado": bool(simulado), "t_ms": l["t_ms"],
               "relogio": "esp32_ms_desde_boot", "amostras": l["amostras"],
               "canais": {c: a[-1][1] for c, a in l["amostras"].items()}, "quadros": l["quadros"]}
        if l["rotulos"]:
            msg["rotulos"] = l["rotulos"]
        json.dumps(msg, allow_nan=False)  # garante JSON padrao antes de enviar
        msgs.append(msg)
    return msgs


class Simulador:
    """Gera linhas NO FORMATO DO FIRMWARE ($S/$F/$M/$I), para testar a entrada sem ESP32."""

    def __init__(self, cfg):
        self.cfg = cfg
        self.t0 = time.time()

    def linhas(self, dt):
        t = time.time() - self.t0
        acel = max(0.0, 45 + 45 * math.sin(t / 3))
        rpm = 1400 + acel * 75 + 80 * math.sin(t * 7)
        vel = 40 + 25 * math.sin(t / 4)
        t_ms = int(t * 1000)
        out = []
        bars = self.cfg.get("barramentos", ["obd", "interno"])
        if "interno" in bars:  # ~827 quadros/s com as taxas do Rel. 008
            ids = {0x110: 100, 0x10C: 100, 0x190: 100, 0x194: 100, 0x293: 100, 0x120: 100, 0x290: 100, 0x2A0: 20,
                   0x130: 10, 0x2AC: 10, 0x2B2: 10, 0x2B4: 10, 0x2BC: 10, 0x2BE: 10, 0x2F8: 10, 0x2A2: 10, 0x2B0: 10, 0x3FF: 10,
                   0x380: 1, 0x3F8: 1, 0x3FA: 1, 0x410: 1}
            b5 = max(0, min(255, round((acel + 16.337) / 0.49505)))
            for cid, hz in ids.items():
                n = int(hz * dt) + (1 if random.random() < (hz * dt) % 1 else 0)
                for _ in range(n):
                    d = [random.randrange(256), random.randrange(16), 0, 0, 0, b5 if cid in (0x110, 0x10C) else 0, 0, 0]
                    out.append(f"$F,{t_ms},{cid:03X},8,{bytes(d).hex().upper()}")
        if "obd" in bars and random.random() < dt * 5:  # ~5 voltas de perguntas por segundo
            dids = {d["did"] for d in self.cfg.get("dids", [])} or {"6403", "6400", "6493", "6413"}
            val = {("6403", "STAT_DREHZAHL_MOTOR_WERT"): rpm, ("6400", "STAT_TEMPERATUR_MOTOR_WERT"): 70 + 15 * (1 - math.exp(-t / 120)),
                   ("6400", "STAT_TEMPERATUR_ANSAUGLUFT_WERT"): 28.0, ("6493", "STAT_EINSPRITZUNG_DAUER_BANK1_WERT"): 1.4 + acel * 0.045,
                   ("6413", "STAT_GETRIEBE_ISTGANG"): 1 if vel < 15 else 2 if vel < 30 else 3 if vel < 45 else 4,
                   ("6411", "STAT_FAHRWERTGEBER_ISTWERT_WERT"): acel, ("E0DD", "STAT_GESCHWINDIGKEIT_RAD_VORNE_WERT"): vel,
                   ("E0DD", "STAT_GESCHWINDIGKEIT_RAD_HINTEN_WERT"): vel * 1.02}
            for (did, sinal), v in val.items():
                if did in dids:
                    ecu = "ABS" if did.startswith("E0") else "DME"
                    out.append(f"$S,{t_ms},{ecu},{did},TABELA,{sinal},{v:.4f}")
        if random.random() < dt * 20:  # analogicos
            per = 120000 / rpm; larg = 1.6 + acel * 0.045
            out.append(f"$M,{int(t * 1e6)},2.1,5.0,{35 + acel * 0.6:.2f},34,90,{rpm:.0f},120")
            out.append(f"$I,{int(t * 50)},{int(t * 1e6)},{larg:.3f},{per - larg:.3f},{per:.3f},{100 * larg / per:.1f},12.5,0.4,{rpm:.0f}")
        out.append("I (1234) PROBE: linha de log humano (deve ser ignorada)")
        return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--porta", default="/dev/ttyUSB0")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--backend", default="http://127.0.0.1:3001")
    ap.add_argument("--barramento", default="interno", help="barramento que o $F escuta (obd|interno)")
    ap.add_argument("--simular", action="store_true")
    grupo_log = ap.add_mutually_exclusive_group()
    grupo_log.add_argument("--salvar", metavar="ARQUIVO", help="grava CAN/ESP32 e sensores Rust no mesmo JSONL da sessao")
    grupo_log.add_argument("--salvar-dir", metavar="PASTA", help="cria JSONL unico com nome de sessao nesta pasta")
    ap.add_argument("--segundos", type=float, default=0, help="para sozinho depois de N s (0 = nunca)")
    a = ap.parse_args()

    if a.simular and (a.salvar or a.salvar_dir):
        ap.error("gravacao nao pode ser combinada com --simular; nao grave dados simulados como ensaio real")

    gravador = None
    caminho_log = a.salvar
    if a.salvar_dir:
        pasta_log = os.path.abspath(os.path.expanduser(a.salvar_dir))
        criado = datetime.now().astimezone().strftime("%Y%m%d_%H%M%S_%f")
        caminho_log = os.path.join(pasta_log, f"telemetria_{criado}.jsonl")
    if caminho_log:
        try:
            gravador = GravadorUnificado(os.path.expanduser(caminho_log))
        except OSError as e:
            ap.error(f"nao consegui criar o log {caminho_log!r}: {e}")

    import socketio  # python-socketio
    cfg = {}
    if os.path.exists(CFG_ARQ):
        cfg = json.load(open(CFG_ARQ))
    leitor = Leitor(a.barramento)
    serial_dev = None
    sio = socketio.Client(reconnection=True)

    @sio.on("send")
    def ao_receber(msg):
        try:
            m = json.loads(msg) if isinstance(msg, str) else msg
        except ValueError:
            return
        if not isinstance(m, dict):
            return
        if m.get("tipo") != "can_config":
            # O backend transmite os snapshots do rustfied aos outros clientes Socket.IO.
            # Guarda o objeto inteiro, com Horario/t_pi_us originais, no mesmo arquivo da UART.
            if gravador and ("t_pi_us" in m or "acel_x" in m or "lat" in m):
                gravador.registrar("rustfied", "sensores", m)
            return
        cfg.clear(); cfg.update(m)
        os.makedirs(os.path.dirname(CFG_ARQ), exist_ok=True)
        json.dump(m, open(CFG_ARQ, "w"), indent=1)
        detalhe = f"{len(m.get('dids', []))} DIDs, barramentos {','.join(m.get('barramentos', []))}; salvo em {CFG_ARQ}"
        if serial_dev:
            serial_dev.write(("#CFG " + json.dumps(m, separators=(",", ":")) + "\n").encode())
            detalhe += "; repassado ao ESP32 (firmware atual ainda não aplica)"
        elif a.simular:
            detalhe += "; aplicado no simulador"
        print("config recebida:", detalhe, flush=True)
        sio.emit("send", {"tipo": "can_config_ok", "detalhe": detalhe})

    sio.connect(a.backend, transports=["websocket"])
    print("conectado ao backend", a.backend, "simulado" if a.simular else a.porta, flush=True)
    print(f"gravacao unificada: {gravador.caminho}" if gravador else "gravacao unificada desligada", flush=True)

    def encerrar(_signum, _frame):
        # systemd envia SIGTERM no stop/restart; passar pelo finally para fechar o JSONL.
        raise KeyboardInterrupt

    signal.signal(signal.SIGTERM, encerrar)
    signal.signal(signal.SIGINT, encerrar)

    def ler_serial():
        nonlocal serial_dev
        import serial
        serial_dev = serial.Serial(a.porta, a.baud, timeout=0.02)
        # 01/12/2026: readline() do pyserial le byte a byte e nao acompanhava 1 Mbps (UART5 com
        # buffer overrun de ~50%). Agora le em blocos e separa as linhas aqui.
        # 02/12/2026: bloco de ate 20 ms (read(65536) com timeout) em vez de acordar a cada
        # punhado de bytes (~300 leituras/s); linhas do bloco separadas de uma vez.
        resto = b""
        while True:
            # read() do pyserial acorda a cada byte que chega ate completar o pedido; dormir
            # 10 ms e pegar o que juntou no buffer do kernel (4 KB; o trafego e ~15 KB/s) gasta menos.
            time.sleep(0.01)
            n = serial_dev.in_waiting
            if not n:
                continue
            bloco = serial_dev.read(n)
            resto += bloco
            if b"\n" not in bloco:
                continue
            *linhas, resto = resto.split(b"\n")
            textos = [l.decode("ascii", "replace").rstrip("\r") for l in linhas]
            if gravador:
                # Preserva cada linha recebida (incluindo $F com ID, DLC e bytes),
                # sem substituir o relogio do ESP32 pelo tempo de chegada do Pi.
                gravador.registrar_linhas(textos)
            for texto in textos:
                leitor.linha(texto)

    if a.simular:
        sim = Simulador(cfg)
        def gerar():
            while True:
                for l in sim.linhas(0.02):
                    leitor.linha(l)
                time.sleep(0.02)
        threading.Thread(target=gerar, daemon=True).start()
    else:
        threading.Thread(target=ler_serial, daemon=True).start()

    t_ini = time.time(); enviados = 0; t_rel = time.time()
    try:
        while not a.segundos or time.time() - t_ini < a.segundos:
            time.sleep(0.1)
            for msg in montar_mensagens(leitor.tirar(), a.simular):
                sio.emit("send", msg); enviados += 1
            if time.time() - t_rel > 5:
                t_rel = time.time()
                print(f"linhas={leitor.cont['linhas']} ignoradas={leitor.cont['ignoradas']} erros={leitor.cont['erros']} fora_faixa={leitor.cont['fora_faixa']} mensagens={enviados} {leitor.ultimo_erro}", flush=True)
    finally:
        print(f"FIM linhas={leitor.cont['linhas']} ignoradas={leitor.cont['ignoradas']} erros={leitor.cont['erros']} mensagens={enviados}", flush=True)
        try:
            sio.disconnect()
        finally:
            if gravador:
                gravador.fechar()
                if not gravador.erro:
                    print(f"log unificado salvo em {gravador.caminho}", flush=True)


if __name__ == "__main__":
    main()
