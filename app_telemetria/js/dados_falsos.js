// Gera um dado falso no mesmo formato do JSON que o rustfied envia (sensor.rs, get_json),
// para testar a tela sem sensores. t = tempo em segundos.
"use strict";

function gerarDadoFalso(t, id = 0) {
  const vel = 40 + 25 * Math.sin(t / 4) + 3 * Math.random();
  return {
    id,
    acel_x: Math.sin(t * 2) * 2, acel_y: Math.cos(t * 1.5) * 1.5, acel_z: 9.8 + Math.random() * 0.3,
    vel_x: Math.sin(t) * 30, vel_y: Math.cos(t * 0.8) * 20, vel_z: Math.sin(t * 0.3) * 10,
    roll: Math.sin(t / 2) * 25, pitch: Math.cos(t / 3) * 5, yaw: ((t * 10) % 360) - 180,
    temp: 30, mag_x: 0, mag_y: 0, mag_z: 0, press_ar: 1013, altitude: 20,
    veloc: vel, veloc_hall: (vel + 1.5 * Math.random()).toFixed(2), rot: "0.00", esterc: 0,
    termopar1: 60 + 20 * Math.sin(t / 10), brake_pressure: Math.max(0, 8 * Math.sin(t / 2)),
    long: -48.8848 + 0.001 * Math.cos(t / 8), lat: -26.2365 + 0.0008 * Math.sin(t / 8), // circulo simulado na UFSC Joinville
    Horario: new Date().toTimeString().slice(0, 8),
  };
}

// Imita a ponte do ESP32 (pi/ponte_esp32.py) nos DOIS barramentos, marcada como simulada.
// Usa um motor de brinquedo coerente (acelerador -> rotacao -> injecao), so para testar telas.
function gerarCanFalso(t) {
  const acel = Math.max(0, 45 + 45 * Math.sin(t / 3));                  // %
  const rpm = 1400 + acel * 75 + 80 * Math.sin(t * 7);                    // rpm
  const vel = 40 + 25 * Math.sin(t / 4);
  const marcha = vel < 15 ? 1 : vel < 30 ? 2 : vel < 45 ? 3 : vel < 60 ? 4 : 5;
  const periodo = 120000 / rpm;                                           // ms, 4 tempos
  const larg = 1.6 + acel * 0.045;                                        // ms
  const tMs = Math.round(t * 1000);
  const msgs = [{
    fonte: "esp32", barramento: "interno", simulado: true, t_ms: tMs,
    canais: { acelerador: +acel.toFixed(1) },
    // quadros recebidos nos ultimos 100 ms, por ID (taxas nominais do Rel. 008)
    quadros: Object.fromEntries(LAV.CAN.broadcast.map((b) => [b.id.toString(16).toUpperCase(), Math.random() < (b.hz / 10) % 1 ? Math.ceil(b.hz / 10) : Math.floor(b.hz / 10)])),
  }, {
    fonte: "esp32", barramento: "analog", simulado: true, t_ms: tMs, // canais analogicos do ESP32 (MAP e bico)
    canais: { map_kpa: +(35 + acel * 0.6).toFixed(1), bico_largura_ms: +larg.toFixed(3), bico_periodo_ms: +periodo.toFixed(2),
      bico_duty_pct: +((100 * larg) / periodo).toFixed(1), rpm_bico: Math.round(rpm) },
  }];
  if (Math.round(t * 10) % 2 === 0) msgs.push({ // OBD: polling ~5 Hz (limitado pela ECU)
    fonte: "esp32", barramento: "obd", simulado: true, t_ms: tMs,
    canais: { rpm_motor: Math.round(rpm), temp_motor: +(70 + 15 * (1 - Math.exp(-t / 120))).toFixed(1), marcha,
      inj_ecu_ms: +(larg - 0.2).toFixed(3), punho_acel: +acel.toFixed(1), abs_v_diant: +vel.toFixed(1), abs_v_tras: +(vel * 1.02).toFixed(1) },
    quadros: { "6F1": 6, "612": 10, "629": 2 },
  });
  return msgs;
}
