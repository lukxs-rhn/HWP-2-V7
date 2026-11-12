#!/usr/bin/env bash
# t05 - Meilenstein 5.4: Fehlerinjektion (sim_flip, sim_glitch, sim_stale), ARQ-Wiederholungen,
#       MAX_RETRIES-Abbruch (Exit 3), Gegenseite verschwindet (Exit 4, Watchdog),
#       Aufraeumen eines abgestuerzten Laufs.
# Fehlerinjektion arbeitet pro Lesevorgang; deshalb hier mit t_poll_us=50 (nicht Busy-Wait),
# sonst waere die Fehlerrate pro Symbol von der Zahl der Leerlesevorgaenge abhaengig.
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
have_bin

FPOLL=${HWP7_FAULT_POLL_US:-50}

retries_total() { echo $(( $(count_re 'Wiederholung: ' "$CD/A.err") + $(count_re 'Wiederholung: ' "$CD/B.err") )); }
retries_visible() { [ "$(retries_total)" -gt 0 ]; }
disturbance_visible() {
    [ $(( $(count_re 'Wiederholung: |CRC-Fehler|SYNC_LOST|Duplikat|verworfen|Protokollfehler' "$CD/A.err") + \
          $(count_re 'Wiederholung: |CRC-Fehler|SYNC_LOST|Duplikat|verworfen|Protokollfehler' "$CD/B.err") )) -gt 0 ]
}

# fault_case name mussWiederholung(1/0) [parameter...]   (Parameter gelten fuer beide Seiten)
fault_case() {
    local name=$1 must=$2
    shift 2
    new_case "$name"
    COMMON=("--sim_delay_us=0" "--t_poll_us=$FPOLL" "$@")
    mkdata rand "$FAULT_BYTES" "$CD/inA"
    mkdata pat "$FAULT_BYTES" "$CD/inB"
    run_pair "$CD/inA" "$CD/inB"
    verify_pair "$name" "$CD/inA" "$CD/inB"
    check "$name: kein Timeout" test "$RC_A" -ne 137 -a "$RC_B" -ne 137
    if [ "$must" = 1 ]; then
        check "$name: Wiederholungen stehen auf STDERR ($(retries_total) gezaehlt)" retries_visible
    elif [ "$must" = 2 ]; then
        echo "  info - $name: reine Verzoegerung moeglich, keine sichtbare Stoerung gefordert"
    else
        check "$name: Stoerung ist in STDERR sichtbar (Wiederholung/CRC/SYNC_LOST/Duplikat)" disturbance_visible
    fi
    echo "      Info: Wiederholungen A=$(count_re 'Wiederholung: ' "$CD/A.err") B=$(count_re 'Wiederholung: ' "$CD/B.err")," \
         "CRC-Fehler A=$(count_re 'CRC-Fehler' "$CD/A.err") B=$(count_re 'CRC-Fehler' "$CD/B.err")," \
         "SYNC_LOST A=$(count_re 'SYNC_LOST:' "$CD/A.err") B=$(count_re 'SYNC_LOST:' "$CD/B.err")"
}

section "Gekippte Datenbits (sim_flip)"
fault_case flip_klein   1 --sim_flip=0.002 --sim_seed=11
fault_case flip_mittel  1 --sim_flip=0.003 --sim_seed=12

section "Taktstoerungen = verlorene/doppelte Symbole (sim_glitch)"
fault_case glitch_klein 0 --sim_glitch=0.0002 --sim_seed=21
fault_case glitch_mittel 0 --sim_glitch=0.0008 --sim_seed=22

section "Verzoegerter Eingang (sim_stale)"
fault_case stale        2 --sim_stale=0.05 --sim_seed=31
fault_case stale_stark  2 --sim_stale=0.3 --sim_seed=32

section "Alles zusammen"
fault_case kombiniert   1 --sim_flip=0.002 --sim_glitch=0.0003 --sim_stale=0.05 --sim_seed=41

section "Stoerung nur auf einer Seite (A empfaengt gestoert, B sauber)"
new_case nur_a
COMMON=("--sim_delay_us=0" "--t_poll_us=$FPOLL" "--sim_seed=51")
A_EXTRA=("--sim_flip=0.004")
mkdata rand "$FAULT_BYTES" "$CD/inA"
mkdata rand "$FAULT_BYTES" "$CD/inB"
run_pair "$CD/inA" "$CD/inB"
verify_pair "nur A gestoert" "$CD/inA" "$CD/inB"
check "nur A gestoert: B wiederholt (Rahmen B->A kamen kaputt bei A an)" has_re 'Wiederholung: ' "$CD/B.err"
check "nur A gestoert: A meldet CRC-/Formatfehler oder SYNC_LOST" has_re 'CRC-Fehler|SYNC_LOST|Formatfehler|verworfen' "$CD/A.err"

section "Wiederholung nach NAK sichtbar mit Grund (6.3 Regel 6, 7.6)"
new_case grund
COMMON=("--sim_delay_us=0" "--t_poll_us=$FPOLL" "--sim_flip=0.004" "--sim_seed=61")
mkdata rand "$FAULT_BYTES" "$CD/inA"
: > "$CD/inB"
run_pair "$CD/inA" "$CD/inB"
verify_pair "Grund" "$CD/inA" "$CD/inB"
check "Wiederholungszeile enthaelt SEQ, Nummer und Grund (NAK|Timeout)" \
    has_re 'Wiederholung: DATA SEQ=[0-9]+, Wiederholung [0-9]+/[0-9]+, Grund: (NAK|Timeout)' "$CD/A.err"

section "MAX_RETRIES ueberschritten -> Exit 3 (B lehnt jeden Block ab: max_payload=10)"
new_case maxretries
COMMON=("--sim_delay_us=0" "--t_poll_us=$FAST_POLL" "--sim_seed=1")
A_EXTRA=("--max_retries=5")
B_EXTRA=("--max_payload=10" "--t_link_dead_ms=3000")
mkdata rand 300 "$CD/inA"
: > "$CD/inB"
run_pair "$CD/inA" "$CD/inB"
check "A: Exit 3 (war $RC_A)" rc_is "$RC_A" 3
check "A: Fehlermeldung 'FEHLER ... MAX_RETRIES' auf STDERR" has_re 'FEHLER.*MAX_RETRIES' "$CD/A.err"
check "A: genau 5 Wiederholungs-Zeilen (war $(count_re 'Wiederholung: ' "$CD/A.err"))" test "$(count_re 'Wiederholung: ' "$CD/A.err")" -eq 5
check "A: Port frei nach Abbruch" slot_zero A
check "A: STDOUT leer" is_empty "$CD/A.out"
check "B: meldet Formatfehler und NAKs" has_re 'Formatfehler.*NAK' "$CD/B.err"
check "B: Exit 4 nach t_link_dead_ms (A weg), war $RC_B" rc_is "$RC_B" 4
check "B: Port frei" slot_zero B

section "Gegenseite verschwindet mitten in der Uebertragung -> Exit 4 (Watchdog 7.4)"
new_case linkdead
COMMON=("--sim_delay_us=0" "--t_poll_us=$FAST_POLL" "--sim_seed=1")
A_EXTRA=("--t_link_dead_ms=2000")
mkdata rand 2000000 "$CD/inA"          # so gross, dass A garantiert noch nicht fertig ist
: > "$CD/inB"
start_pair "$CD/inA" "$CD/inB"
if wait_for 'Gegenseite erkannt' "$CD/A.err" 30; then t_ok "A hat Gegenseite erkannt"; else t_fail "A hat Gegenseite nie erkannt"; fi
kill -9 "$PID_B" 2> /dev/null
wait "$PID_B" 2> /dev/null
START=$(date +%s)
wait "$PID_A"; RC_A=$?
END=$(date +%s)
check "A: Exit 4 (war $RC_A)" rc_is "$RC_A" 4
check "A: Meldung 'Verbindung verloren'" has_re 'Verbindung verloren' "$CD/A.err"
check "A: Abbruch ca. t_link_dead_ms nach dem Ausfall (< 10 s, war $((END - START)) s)" test $((END - START)) -lt 10
check "A: Port frei" slot_zero A
check "A: STDOUT leer" is_empty "$CD/A.out"

section "Neustart nach abgestuerztem Lauf (Simulationsdatei NICHT geloescht, B war mit kill -9 weg)"
for order in AB BA; do
    new_case "restart_$order"
    KEEP_SIM=1
    ORDER=$order
    COMMON=("--sim_delay_us=0" "--t_poll_us=$FAST_POLL" "--sim_seed=1")
    mkdata rand 2000 "$CD/inA"
    mkdata text 1500 "$CD/inB"
    # Simulationsdatei mit "Schmutz" einer toten Gegenseite praeparieren: Slot B treibt, PID existiert nicht
    # (Aufbau SimShared: ddr[2], port[2], pid[2] als uint32 little endian)
    printf '\000\360\000\377\000\000\000\000\377\377\377\177' | dd of="$SIM" bs=1 count=12 conv=notrunc 2> /dev/null
    run_pair "$CD/inA" "$CD/inB"
    verify_pair "Neustart $order" "$CD/inA" "$CD/inB"
done
rm -f "$SIM"

finish_test
