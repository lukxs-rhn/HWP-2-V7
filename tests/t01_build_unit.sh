#!/usr/bin/env bash
# t01 - Kompiliert ohne Warnungen (-Wall -Wextra), CRC-/Rahmen-Unit-Test (Meilenstein 5.2),
#       Layer-1-Unit-Test ohne Threads.
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"

section "Build ohne Warnungen (-std=c++17 -Wall -Wextra)"
if ! command -v "$CXX" > /dev/null 2>&1; then
    t_fail "Compiler $CXX nicht gefunden (CXX=... setzen)"
    finish_test
    exit $?
fi
FLAGS="-std=c++17 -O3 -Wall -Wextra"

# Jede Uebersetzungseinheit einzeln; jede Ausgabe des Compilers gilt als Warnung.
for f in src/main.cpp src/common/config.cpp src/common/log.cpp src/phy/phy.cpp \
         src/link/link.cpp src/link/frame.cpp src/link/crc16.cpp; do
    out=$("$CXX" $FLAGS -fsyntax-only "$ROOT/$f" 2>&1)
    if [ -z "$out" ]; then t_ok "$f ohne Warnungen"; else t_fail "$f: Warnungen/Fehler"; echo "$out" | head -20 | sed 's/^/      /'; fi
done
out=$("$CXX" $FLAGS -DHWP_SIM -fsyntax-only "$ROOT/src/phy/port_sim.cpp" 2>&1)
if [ -z "$out" ]; then t_ok "src/phy/port_sim.cpp ohne Warnungen"; else t_fail "src/phy/port_sim.cpp: Warnungen"; echo "$out" | head -20 | sed 's/^/      /'; fi
# port_b15.cpp braucht <b15f/b15f.h> (nur Laborrechner): nur pruefen, wenn vorhanden
if echo '#include <b15f/b15f.h>' | "$CXX" -x c++ -fsyntax-only - > /dev/null 2>&1; then
    out=$("$CXX" $FLAGS -fsyntax-only "$ROOT/src/phy/port_b15.cpp" 2>&1)
    if [ -z "$out" ]; then t_ok "src/phy/port_b15.cpp ohne Warnungen"; else t_fail "src/phy/port_b15.cpp: Warnungen"; echo "$out" | head -20 | sed 's/^/      /'; fi
else
    echo "  skip - port_b15.cpp (b15f-Header fehlt, nur auf dem Laborrechner pruefbar)"
fi

# Gesamtbuild der Simulation mit denselben Flags wie das Makefile, ebenfalls ohne Ausgabe
out=$(cd "$ROOT" && "$CXX" $FLAGS -DHWP_SIM -o "$WORK/hwp7_sim_warncheck" \
      src/main.cpp src/common/config.cpp src/common/log.cpp src/phy/phy.cpp src/link/link.cpp \
      src/link/frame.cpp src/link/crc16.cpp src/phy/port_sim.cpp 2>&1)
if [ -z "$out" ]; then t_ok "hwp7_sim: Link-Schritt ohne Warnungen"; else t_fail "hwp7_sim: Warnungen beim Linken"; echo "$out" | head -20 | sed 's/^/      /'; fi

section "Unit-Test CRC + Rahmenformat (tests/unit_frame.cpp)"
if "$CXX" $FLAGS -o "$WORK/unit_frame" "$ROOT/tests/unit_frame.cpp" "$ROOT/src/link/crc16.cpp" "$ROOT/src/link/frame.cpp" 2> "$WORK/uf.log" \
   && [ ! -s "$WORK/uf.log" ]; then
    t_ok "unit_frame baut ohne Warnungen"
    if "$WORK/unit_frame"; then t_ok "unit_frame: alle Pruefungen"; else t_fail "unit_frame: Pruefungen fehlgeschlagen"; fi
else
    t_fail "unit_frame baut nicht oder mit Warnungen"
    head -20 "$WORK/uf.log" | sed 's/^/      /'
fi

section "Unit-Test Layer 1 (tests/unit_phy.cpp)"
if "$CXX" $FLAGS -o "$WORK/unit_phy" "$ROOT/tests/unit_phy.cpp" "$ROOT/src/phy/phy.cpp" "$ROOT/src/common/log.cpp" 2> "$WORK/up.log" \
   && [ ! -s "$WORK/up.log" ]; then
    t_ok "unit_phy baut ohne Warnungen"
    if "$WORK/unit_phy" 2> /dev/null; then t_ok "unit_phy: alle Pruefungen"; else t_fail "unit_phy: Pruefungen fehlgeschlagen"; "$WORK/unit_phy" 2>&1 | grep -E 'FAIL|open' | head; fi
else
    t_fail "unit_phy baut nicht oder mit Warnungen"
    head -20 "$WORK/up.log" | sed 's/^/      /'
fi

finish_test
