#!/usr/bin/env bash
# tests/run_all.sh - startet alle Simulationstests (Einstieg: "make test").
#
#   bash tests/run_all.sh              alle Tests
#   bash tests/run_all.sh t03 t05      nur Tests, deren Dateiname mit t03 bzw. t05 beginnt
#   HWP7_QUICK=1 bash tests/run_all.sh kleine Dateien statt 100 kB, kuerzere Fehlerlaeufe
#
# Umgebungsvariablen siehe tests/lib.sh. Jeder Test raeumt die Simulationsdatei
# (Standard /tmp/hwp7_sim.bin) vor jedem Lauf weg und hat einen Timeout (HWP7_TIMEOUT, Standard 120 s).
# Exit-Code 0 nur, wenn alles bestanden ist.

DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$DIR/.." && pwd)

if [ "${HWP7_QUICK:-0}" = 1 ]; then
    export HWP7_BIG=${HWP7_BIG:-20000}
    export HWP7_FAULT_BYTES=${HWP7_FAULT_BYTES:-1024}
fi

for tool in cmp sha256sum od mkfifo seq head dd sed grep awk; do
    command -v "$tool" > /dev/null 2>&1 || { echo "FEHLER: Werkzeug '$tool' fehlt" >&2; exit 2; }
done

BIN=${HWP7_BIN:-$ROOT/hwp7_sim}
if [ ! -x "$BIN" ]; then
    echo "hwp7_sim fehlt, baue mit 'make sim' ..."
    (cd "$ROOT" && make sim) || { echo "FEHLER: make sim fehlgeschlagen" >&2; exit 2; }
fi

rm -f "${HWP7_SIM_PATH:-/tmp/hwp7_sim.bin}"

if [ $# -gt 0 ]; then
    FILES=()
    for p in "$@"; do FILES+=("$DIR"/"$p"*.sh); done
else
    FILES=("$DIR"/t[0-9][0-9]_*.sh)
fi

TOTAL=0
BAD=()
START=$(date +%s)
for f in "${FILES[@]}"; do
    [ -f "$f" ] || { echo "Test nicht gefunden: $f" >&2; BAD+=("$(basename "$f") (fehlt)"); continue; }
    name=$(basename "$f")
    echo
    echo "################ $name ################"
    t0=$(date +%s)
    bash "$f"
    rc=$?
    t1=$(date +%s)
    TOTAL=$((TOTAL + 1))
    if [ $rc -eq 0 ]; then
        echo ">>> $name: BESTANDEN ($((t1 - t0)) s)"
    else
        echo ">>> $name: FEHLGESCHLAGEN (Exit $rc, $((t1 - t0)) s)"
        BAD+=("$name")
    fi
done
rm -f "${HWP7_SIM_PATH:-/tmp/hwp7_sim.bin}"

echo
echo "================ Zusammenfassung ================"
echo "Testdateien: $TOTAL, fehlgeschlagen: ${#BAD[@]}, Dauer $(( $(date +%s) - START )) s"
if [ ${#BAD[@]} -gt 0 ]; then
    for b in "${BAD[@]}"; do echo "  FEHLGESCHLAGEN: $b"; done
    exit 1
fi
echo "ALLES BESTANDEN"
exit 0
