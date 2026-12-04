#!/bin/sh
# Abre (ou reabre) a janela de teste da Fase A na tela do Pi, com perfil proprio.
# Nao toca na janela de producao (perfil lav-kiosk).
P="lav-""fase-a"
pkill -f "user-data-dir=/home/pi/.config/$P" 2>/dev/null
sleep 1
export WAYLAND_DISPLAY=wayland-1 XDG_RUNTIME_DIR=/run/user/1000
URL="http://localhost:8080/fase_a/index.html?${1:-demo=1&tela=analises&ensaio=exemplos/TESTEOITO_FUNFANDO.csv}"
setsid chromium-browser --ozone-platform=wayland --user-data-dir=/home/pi/.config/$P \
  --start-maximized --noerrdialogs --disable-session-crashed-bubble --no-first-run \
  --app="$URL" >/tmp/fase_a_chromium.log 2>&1 </dev/null &
