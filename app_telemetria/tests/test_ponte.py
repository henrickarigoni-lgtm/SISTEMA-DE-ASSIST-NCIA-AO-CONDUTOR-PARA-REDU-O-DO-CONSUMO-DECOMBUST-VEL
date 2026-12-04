"""Regressao da ponte do ESP32 (pi/ponte_esp32.py). Sem serial, sem backend: so o leitor,
o simulador e a montagem das mensagens.   Rodar:  python -m unittest discover -s tests -v
"""
import importlib.util, json, math, os, unittest

AQUI = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("ponte", os.path.join(AQUI, "..", "pi", "ponte_esp32.py"))
ponte = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ponte)


def ler(*linhas, barramento="interno"):
    L = ponte.Leitor(barramento)
    for l in linhas:
        L.linha(l)
    return L, L.tirar()


class QuadroF(unittest.TestCase):
    def test_quadro_valido_decodifica_acelerador(self):
        L, lotes = ler("$F,1300,110,8,2A050000006E0000")  # b5 = 0x6E = 110
        self.assertEqual(L.cont["erros"], 0)
        self.assertEqual(lotes["interno"]["quadros"], {"110": 1})
        self.assertEqual(lotes["interno"]["amostras"]["acelerador"], [[1300, round(110 * 0.49505 - 16.337, 6)]])

    def test_payload_curto_dlc8_com_6_bytes_e_erro(self):  # achado 3: antes virava acelerador -13,37
        L, lotes = ler("$F,1300,110,8,2A0500000006")
        self.assertEqual(L.cont["erros"], 1)
        self.assertNotIn("interno", lotes)

    def test_payload_longo_e_erro(self):
        L, lotes = ler("$F,1300,110,8,2A050000006E000011")
        self.assertEqual(L.cont["erros"], 1)
        self.assertEqual(lotes, {})

    def test_hex_invalido_e_erro(self):
        for l in ("$F,1,110,8,ZZ050000006E0000", "$F,1,1G0,8,0000000000000000", "$F,1,,8,0000000000000000"):
            L, lotes = ler(l)
            self.assertEqual(L.cont["erros"], 1, l)
            self.assertEqual(lotes, {}, l)

    def test_dlc_invalido_e_id_fora_do_limite(self):
        for l in ("$F,1,110,9,000000000000000000", "$F,1,110,-1,", "$F,1,110,x,00", "$F,1,800,1,00"):
            L, _ = ler(l)
            self.assertEqual(L.cont["erros"], 1, l)

    def test_dlc_zero_e_id_estendido_validos(self):
        L, lotes = ler("$F,5,123,0,", "$F,6,18DAF110,2,0102")
        self.assertEqual(L.cont["erros"], 0)
        self.assertEqual(lotes["interno"]["quadros"], {"123": 1, "18DAF110": 1})

    def test_0x110_com_dlc_menor_nao_decodifica(self):
        L, lotes = ler("$F,5,110,4,00000000")
        self.assertEqual(L.cont["erros"], 0)
        self.assertEqual(lotes["interno"]["amostras"], {})

    def test_acelerador_fora_da_faixa_segue_mas_e_contado(self):
        L, lotes = ler("$F,5,110,8,0000000000000000")  # b5 = 0 -> -16,3 %
        self.assertEqual(L.cont["fora_faixa"], 1)
        self.assertAlmostEqual(lotes["interno"]["amostras"]["acelerador"][0][1], -16.337)


class LinhaS(unittest.TestCase):
    def test_valida(self):
        L, lotes = ler("$S,1200,DME,6403,DREHZAHL_MR,STAT_DREHZAHL_MOTOR_WERT,1450.25")
        self.assertEqual(lotes["obd"]["amostras"]["rpm_motor"], [[1200, 1450.25]])

    def test_nan_e_infinity_sao_erro(self):  # achado 3
        for v in ("nan", "NaN", "inf", "-inf", "Infinity", "", "1,5"):
            L, lotes = ler(f"$S,1200,DME,6403,DREHZAHL_MR,STAT_DREHZAHL_MOTOR_WERT,{v}")
            self.assertEqual(L.cont["erros"], 1, v)
            self.assertEqual(lotes, {}, v)

    def test_campos_errados(self):
        for l in ("$S,quebrada", "$S,x,DME,6403,T,S,1", "$S,1,XYZ,6403,T,S,1", "$S,1,DME,64,T,S,1"):
            L, _ = ler(l)
            self.assertEqual(L.cont["erros"], 1, l)

    def test_rpm_fora_da_faixa_e_contado(self):
        L, lotes = ler("$S,1,DME,6403,DREHZAHL_MR,STAT_DREHZAHL_MOTOR_WERT,99999")
        self.assertEqual(L.cont["fora_faixa"], 1)
        self.assertEqual(L.cont["erros"], 0)

    def test_sinal_sem_canal_vira_uds_com_rotulo(self):
        _, lotes = ler("$S,1,DME,6404,SPANNUNG_MR,STAT_X,3.3")
        self.assertIn("uds_6404_stat_x", lotes["obd"]["amostras"])
        self.assertEqual(lotes["obd"]["rotulos"]["uds_6404_stat_x"], "DME 0x6404 STAT_X")


class Analogicos(unittest.TestCase):
    def test_map_e_bico(self):
        L, lotes = ler("$M,1400000,2.1180,5.0000,101.20,99.80,102.10,0,120",
                       "$I,7,1500000,2.450,80.300,82.750,2.96,12.40,0.38,1450")
        a = lotes["analog"]["amostras"]
        self.assertEqual(a["map_kpa"], [[1400, 101.2]])
        self.assertEqual(a["bico_largura_ms"], [[1500, 2.45]])
        self.assertEqual(a["rpm_bico"], [[1500, 1450.0]])

    def test_analogico_nan_e_erro(self):
        L, lotes = ler("$M,1400000,2.1,5.0,nan,99,102,0,120", "$I,7,1500000,inf,80,82,2,12,0.3,1450")
        self.assertEqual(L.cont["erros"], 2)
        self.assertEqual(lotes, {})


class Gerais(unittest.TestCase):
    def test_log_humano_e_cabecalho_ignorados(self):
        L, _ = ler("I (1234) PROBE: oi", "$H,v2,t_ms,ecu,did,tabela,sinal,valor")
        self.assertEqual((L.cont["ignoradas"], L.cont["erros"], L.cont["linhas"]), (2, 0, 0))

    def test_lote_preserva_todas_as_amostras_e_horarios(self):  # achado 2
        _, lotes = ler(*[f"$S,{1000 + 130 * k},DME,6403,T,STAT_DREHZAHL_MOTOR_WERT,{1500 + k}" for k in range(5)])
        a = lotes["obd"]["amostras"]["rpm_motor"]
        self.assertEqual([t for t, _ in a], [1000, 1130, 1260, 1390, 1520])
        self.assertEqual(lotes["obd"]["t_ms"], 1520)

    def test_mensagens_sao_json_estrito(self):
        _, lotes = ler("$S,1,DME,6403,T,STAT_DREHZAHL_MOTOR_WERT,1500", "$F,2,110,8,000000000050000")  # 2a: erro
        msgs = ponte.montar_mensagens(lotes, simulado=True)
        for m in msgs:
            json.dumps(m, allow_nan=False)
            self.assertTrue(m["simulado"])
            self.assertEqual(m["relogio"], "esp32_ms_desde_boot")
        self.assertEqual(msgs[0]["canais"]["rpm_motor"], 1500.0)

    def test_montar_recusa_nan_se_escapar(self):
        lotes = {"obd": {"amostras": {"x": [[1, math.nan]]}, "quadros": {}, "t_ms": 1, "rotulos": {}}}
        with self.assertRaises(ValueError):
            ponte.montar_mensagens(lotes, simulado=False)

    def test_simulador_passa_pelo_leitor_sem_erros(self):
        sim = ponte.Simulador({"barramentos": ["obd", "interno"], "dids": [{"did": "6403"}, {"did": "E0DD"}]})
        L = ponte.Leitor("interno")
        for _ in range(50):
            for l in sim.linhas(0.02):
                L.linha(l)
        lotes = L.tirar()
        self.assertEqual(L.cont["erros"], 0)
        n = sum(lotes["interno"]["quadros"].values())
        self.assertTrue(700 <= n <= 950, n)  # ~827 quadros/s nominais (Rel. 008)
        self.assertEqual(sorted(lotes["obd"]["amostras"]), ["abs_v_diant", "abs_v_tras", "rpm_motor"])
        for m in ponte.montar_mensagens(lotes, True):
            json.dumps(m, allow_nan=False)


if __name__ == "__main__":
    unittest.main()
