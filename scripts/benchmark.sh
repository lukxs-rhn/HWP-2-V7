#!/usr/bin/env bash
# scripts/benchmark.sh - Meilenstein 5.5: Durchsatz je Richtung, mit und ohne Fehlerinjektion.
# Ausgabe: CSV auf STDOUT (Kopfzeile + eine Zeile je Messung), Fortschritt/Meldungen auf STDERR.
#
# Simulation (Standard):   bash scripts/benchmark.sh > ergebnis.csv
# Konfiguration per Umgebungsvariablen:
#   HWP7_BIN        Binary (Standard: <repo>/hwp7_sim)
#   SIZES           Nutzdatengroessen in Byte je Richtung, Leerzeichen getrennt (Standard: "1024 16384 65536")
#   RUNS            Wiederholungen je Messung (Standard: 3)
#   MODES           a2b b2a both (Standard: alle drei)
#   SCENARIOS       Namen aus der Liste unten, Leerzeichen getrennt (Standard: clean flip glitch stale)
#   POLL_US         t_poll_us (Standard: 0 bei >= 2 Kernen, sonst 20; bei Fehlerinjektion min. 50)
#   SIM_DELAY_US    sim_delay_us, kuenstliche Portdauer (Standard 0; ~1000 bildet das B15 nach)
#   TIMEOUT         Sekunden je Lauf (Standard 600)
#   EXTRA_ARGS      zusaetzliche Parameter fuer beide Seiten, z. B. "--max_payload=128 --t_ack_chars=700"
#
# Spalten:
#   scenario, mode, bytes_per_dir, run, elapsed_s, bytes_per_s_per_dir, bytes_per_s_total,
#   retries_A, retries_B, crc_errors_A, crc_errors_B, sync_lost_A, sync_lost_B, exit_A, exit_B, data_ok
# elapsed_s ist die Wanduhrzeit des ganzen Paares von Start bis zum Ende BEIDER Prozesse. Sie enthaelt
# also den Abschluss (DONE-Handshake, ggf. bis zu t_done_stall_ms = 1 s Stillstandserkennung).
# Fuer kurze Dateien ist bytes_per_s dadurch zu klein; aussagekraeftig sind die grossen Groessen.
# data_ok = 1, wenn cmp und sha256sum fuer beide Richtungen identisch sind UND beide Exit-Codes 0 sind.
#
# Echtes B15: dieses Skript misst nur die Simulation (zwei Prozesse auf einem Rechner). Fuer die Boards
# siehe scripts/compare_tools.sh (Zeile hwp7, Seite B per ssh auf dem zweiten Laborrechner).

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
BIN=${HWP7_BIN:-$ROOT/hwp7_sim}
SIM=${HWP7_SIM_PATH:-/tmp/hwp7_sim.bin}
SIZES=${SIZES:-"1024 16384 65536"}
RUNS=${RUNS:-3}
MODES=${MODES:-"a2b b2a both"}
SCENARIOS=${SCENARIOS:-"clean flip glitch stale"}
SIM_DELAY_US=${SIM_DELAY_US:-0}
TIMEOUT=${TIMEOUT:-600}
EXTRA_ARGS=${EXTRA_ARGS:-}

if [ -n "${POLL_US:-}" ]; then BASE_POLL=$POLL_US
elif [ "$(nproc 2>/dev/null || echo 1)" -ge 2 ]; then BASE_POLL=0
else BASE_POLL=20; fi
FAULT_POLL=$BASE_POLL
[ "$FAULT_POLL" -lt 50 ] && FAULT_POLL=50    # Stoerungen sind pro Lesevorgang definiert: nicht im Busy-Wait messen

[ -x "$BIN" ] || { echo "FEHLER: $BIN nicht vorhanden (make sim)" >&2; exit 2; }
command -v sha256sum > /dev/null || { echo "FEHLER: sha256sum fehlt" >&2; exit 2; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/hwp7bench.XXXXXX")
PIDS=()
trap 'for p in "${PIDS[@]}"; do kill -9 "$p" 2>/dev/null; done; rm -rf "$WORK"' EXIT

# Szenario -> Parameter und Poll-Zeit
scenario_args() {
    case $1 in
        clean)  echo "--t_poll_us=$BASE_POLL" ;;
        flip)   echo "--t_poll_us=$FAULT_POLL --sim_flip=0.002" ;;
        flip_hoch) echo "--t_poll_us=$FAULT_POLL --sim_flip=0.004" ;;
        glitch) echo "--t_poll_us=$FAULT_POLL --sim_glitch=0.0003" ;;
        stale)  echo "--t_poll_us=$FAULT_POLL --sim_stale=0.1" ;;
        mix)    echo "--t_poll_us=$FAULT_POLL --sim_flip=0.002 --sim_glitch=0.0002 --sim_stale=0.05" ;;
        *) echo "unbekanntes Szenario: $1" >&2; return 1 ;;
    esac
}

cnt() { local n; n=$(grep -c -E "$1" "$2" 2>/dev/null); echo "${n:-0}"; }
now() { date +%s.%N; }

printf 'scenario,mode,bytes_per_dir,run,elapsed_s,bytes_per_s_per_dir,bytes_per_s_total,retries_A,retries_B,crc_errors_A,crc_errors_B,sync_lost_A,sync_lost_B,exit_A,exit_B,data_ok\n'

for size in $SIZES; do
    head -c "$size" /dev/urandom > "$WORK/dataA.$size"
    head -c "$size" /dev/urandom > "$WORK/dataB.$size"
done
: > "$WORK/empty"

for sc in $SCENARIOS; do
    args=$(scenario_args "$sc") || exit 2
    for mode in $MODES; do
        for size in $SIZES; do
            for run in $(seq 1 "$RUNS"); do
                case $mode in
                    a2b)  inA="$WORK/dataA.$size"; inB="$WORK/empty"; nb=$size; dirs=1 ;;
                    b2a)  inA="$WORK/empty"; inB="$WORK/dataB.$size"; nb=$size; dirs=1 ;;
                    both) inA="$WORK/dataA.$size"; inB="$WORK/dataB.$size"; nb=$size; dirs=2 ;;
                    *) echo "unbekannter Modus $mode" >&2; exit 2 ;;
                esac
                rm -f "$SIM"
                echo "[bench] $sc $mode $size B Lauf $run/$RUNS ..." >&2
                t0=$(now)
                # shellcheck disable=SC2086
                "$BIN" A --sim_path="$SIM" --sim_delay_us="$SIM_DELAY_US" --sim_seed="$run" $args $EXTRA_ARGS \
                    < "$inA" > "$WORK/A.out" 2> "$WORK/A.err" &
                pa=$!; PIDS+=($pa)
                # shellcheck disable=SC2086
                "$BIN" B --sim_path="$SIM" --sim_delay_us="$SIM_DELAY_US" --sim_seed="$run" $args $EXTRA_ARGS \
                    < "$inB" > "$WORK/B.out" 2> "$WORK/B.err" &
                pb=$!; PIDS+=($pb)
                ( sleep "$TIMEOUT"; kill -9 "$pa" "$pb" ) > /dev/null 2>&1 &
                wd=$!; PIDS+=($wd)
                wait "$pa"; ea=$?
                wait "$pb"; eb=$?
                t1=$(now)
                kill "$wd" 2> /dev/null

                ok=1
                [ "$ea" -eq 0 ] && [ "$eb" -eq 0 ] || ok=0
                if [ "$mode" != b2a ]; then
                    cmp -s "$inA" "$WORK/B.out" && [ "$(sha256sum < "$inA")" = "$(sha256sum < "$WORK/B.out")" ] || ok=0
                else
                    [ ! -s "$WORK/B.out" ] || ok=0
                fi
                if [ "$mode" != a2b ]; then
                    cmp -s "$inB" "$WORK/A.out" && [ "$(sha256sum < "$inB")" = "$(sha256sum < "$WORK/A.out")" ] || ok=0
                else
                    [ ! -s "$WORK/A.out" ] || ok=0
                fi

                awk -v sc="$sc" -v mode="$mode" -v n="$nb" -v run="$run" -v t0="$t0" -v t1="$t1" -v dirs="$dirs" \
                    -v ra="$(cnt 'Wiederholung: ' "$WORK/A.err")" -v rb="$(cnt 'Wiederholung: ' "$WORK/B.err")" \
                    -v ca="$(cnt 'CRC-Fehler' "$WORK/A.err")" -v cb="$(cnt 'CRC-Fehler' "$WORK/B.err")" \
                    -v sa="$(cnt 'SYNC_LOST:' "$WORK/A.err")" -v sb="$(cnt 'SYNC_LOST:' "$WORK/B.err")" \
                    -v ea="$ea" -v eb="$eb" -v ok="$ok" 'BEGIN {
                        el = t1 - t0; if (el <= 0) el = 0.001;
                        printf "%s,%s,%d,%d,%.3f,%.1f,%.1f,%d,%d,%d,%d,%d,%d,%d,%d,%d\n",
                               sc, mode, n, run, el, n / el, n * dirs / el, ra, rb, ca, cb, sa, sb, ea, eb, ok }'
            done
        done
    done
done
