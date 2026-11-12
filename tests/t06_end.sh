#!/usr/bin/env bash
# t06 - Dateiende, leere Eingabe, Ctrl+C (Exit 130), Warten auf Gegenseite, Start-Reihenfolge,
#       Freigabe des Ports (DDRA = 0, PORTA = 0).
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
have_bin

section "Dateiende / leere Eingabe"
new_case eof_beide_leer
: > "$CD/inA"; : > "$CD/inB"
run_pair "$CD/inA" "$CD/inB"
verify_pair "beide leer" "$CD/inA" "$CD/inB"
check "beide leer: EOF gesendet und empfangen gemeldet" has_re 'EOF gesendet und bestaetigt' "$CD/A.err"
check "beide leer: EOF empfangen gemeldet" has_re 'EOF empfangen' "$CD/B.err"
check "beide leer: Ende mit Grund (a|b|c)" has_re 'Beenden \(Grund [abc]\)' "$CD/A.err"
check "beide leer: Port beider Seiten frei" slot_zero A
check "beide leer: Port B frei" slot_zero B
check "beide leer: komplette Simulationsdatei im Ruhezustand" test "$(sim_state)" = "0 0 0 0"

new_case eof_bytes_exakt
printf 'x' > "$CD/inA"
printf '\000' > "$CD/inB"          # einzelnes NUL-Byte
run_pair "$CD/inA" "$CD/inB"
verify_pair "1 Byte / 1 NUL" "$CD/inA" "$CD/inB"
check "NUL-Byte: B-Ausgabe genau 1 Byte" test "$(wc -c < "$CD/A.out")" -eq 1

new_case eof_ohne_newline
printf 'ohne Zeilenende' > "$CD/inA"
printf 'auch ohne' > "$CD/inB"
run_pair "$CD/inA" "$CD/inB"
verify_pair "ohne Newline" "$CD/inA" "$CD/inB"

new_case stdin_geschlossen
clear_sim
launch A /dev/null A "${COMMON[@]}"; PID_A=$LAUNCHED
launch B /dev/null B "${COMMON[@]}"; PID_B=$LAUNCHED
wait_pair
check "STDIN=/dev/null beidseitig: Exit 0 / 0" test "$RC_A$RC_B" = "00"
check "STDIN=/dev/null: STDOUT leer" test ! -s "$CD/A.out" -a ! -s "$CD/B.out"

section "Start-Reihenfolge: Gegenseite startet spaeter (Pull-up, 3.6)"
for order in AB BA; do
    new_case "spaet_$order"
    ORDER=$order
    ORDER_GAP=2
    mkdata rand 800 "$CD/inA"
    mkdata text 600 "$CD/inB"
    run_pair "$CD/inA" "$CD/inB"
    verify_pair "$order mit 2 s Vorsprung" "$CD/inA" "$CD/inB"
done
ORDER_GAP=

section "Einseitiger Start: wartet auf Gegenseite (7.4), Ctrl+C -> Exit 130, Port frei"
new_case allein
clear_sim
open_fifo inA 'Daten ohne Gegenseite\n' 120
FA=$FIFO; FAPID=$FIFO_PID
launch A "$FA" A "${COMMON[@]}"; PID_A=$LAUNCHED
if wait_for 'Start Seite A' "$CD/A.err" 10; then t_ok "A gestartet"; else t_fail "A startet nicht"; fi
if wait_for 'warte auf Gegenseite' "$CD/A.err" 12; then t_ok "A meldet nach ca. 5 s 'warte auf Gegenseite'"; else t_fail "keine Meldung 'warte auf Gegenseite' (7.4)"; fi
check "A laeuft weiter, solange die Gegenseite fehlt" kill -0 "$PID_A"
kill -INT "$PID_A"
wait "$PID_A"; RC_A=$?
check "SIGINT: Exit 130 (war $RC_A)" rc_is "$RC_A" 130
check "SIGINT: Meldung auf STDERR" has_re 'Abbruch durch Signal' "$CD/A.err"
check "SIGINT: STDOUT leer (keine Nutzdaten empfangen)" is_empty "$CD/A.out"
check "SIGINT: Port frei (DDRA=0, PORTA=0)" slot_zero A
check "SIGINT: Statistik/Ende-Zeile trotzdem ausgegeben" has_re 'Ende, Exit-Code 130' "$CD/A.err"
kill "$FAPID" 2> /dev/null

section "Ctrl+C und SIGTERM mitten in der Uebertragung, Gegenseite merkt es (Exit 4)"
for sig in INT TERM; do
    new_case "sig_$sig"
    COMMON=("--sim_delay_us=0" "--t_poll_us=$FAST_POLL" "--sim_seed=1")
    B_EXTRA=("--t_link_dead_ms=2000")
    open_fifo inA 'x\n' 120; FA=$FIFO; FAPID=$FIFO_PID
    open_fifo inB 'y\n' 120; FB=$FIFO; FBPID=$FIFO_PID
    start_pair "$FA" "$FB"
    if wait_for 'Gegenseite erkannt' "$CD/A.err" 30 && wait_for 'Gegenseite erkannt' "$CD/B.err" 30; then
        t_ok "$sig: Verbindung steht"
    else
        t_fail "$sig: Verbindung kam nicht zustande"
    fi
    wait_for 'x' "$CD/B.out" 10 || true
    wait_for 'y' "$CD/A.out" 10 || true
    kill -"$sig" "$PID_A"
    wait "$PID_A"; RC_A=$?
    check "$sig: A Exit 130 (war $RC_A)" rc_is "$RC_A" 130
    check "$sig: A Port frei" slot_zero A
    check "$sig: A hat zuvor empfangene Daten ausgegeben (y)" test "$(cat "$CD/A.out")" = "y"
    check "$sig: B hat Daten von A erhalten (x)" test "$(cat "$CD/B.out")" = "x"
    wait "$PID_B"; RC_B=$?
    check "$sig: B Watchdog -> Exit 4 (war $RC_B)" rc_is "$RC_B" 4
    check "$sig: B Port frei" slot_zero B
    check "$sig: Simulationsdatei im Ruhezustand" test "$(sim_state)" = "0 0 0 0"
    kill "$FAPID" "$FBPID" 2> /dev/null
done

section "Ctrl+C auf beiden Seiten gleichzeitig"
new_case beide_int
open_fifo inA 'a\n' 120; FA=$FIFO; FAPID=$FIFO_PID
open_fifo inB 'b\n' 120; FB=$FIFO; FBPID=$FIFO_PID
start_pair "$FA" "$FB"
wait_for 'Gegenseite erkannt' "$CD/A.err" 30 || true
wait_for 'Gegenseite erkannt' "$CD/B.err" 30 || true
kill -INT "$PID_A" "$PID_B"
wait_pair
check "beide: Exit 130 / 130 (war $RC_A / $RC_B)" test "$RC_A$RC_B" = "130130"
check "beide: Simulationsdatei im Ruhezustand" test "$(sim_state)" = "0 0 0 0"
kill "$FAPID" "$FBPID" 2> /dev/null

section "Port-Freigabe nach Normalende, auch wenn die Gegenseite zuerst geht"
new_case frei
mkdata rand 3000 "$CD/inA"
: > "$CD/inB"
run_pair "$CD/inA" "$CD/inB"
verify_pair "frei" "$CD/inA" "$CD/inB"
check "frei: DDRA/PORTA beider Seiten 0" test "$(sim_state)" = "0 0 0 0"

section "Seite doppelt gestartet (A und A): Verhalten nur dokumentiert, nicht erzwingbar in der Simulation"
# In der Simulation teilen sich zwei Prozesse mit derselben Seite DENSELBEN Slot in der Datei, die
# Plausibilitaetspruefung (2.3) kann dort den Konflikt nicht sicher erkennen. Wir pruefen nur,
# dass beide Programme beendet werden koennen und den Port freigeben (kein Haengen, kein Absturz).
new_case doppelt
clear_sim
launch A /dev/null A1 "${COMMON[@]}"; P1=$LAUNCHED
sleep 0.3
launch A /dev/null A2 "${COMMON[@]}"; P2=$LAUNCHED
sleep 3
kill -INT "$P1" "$P2" 2> /dev/null
wait "$P1"; R1=$?
wait "$P2"; R2=$?
echo "  info - Exit-Codes bei doppelter Seite A: $R1 / $R2 (erwartet: 2 bei erkanntem Konflikt, sonst 130/0/4)"
check "doppelte Seite: weder Absturz (Signal 11/6) noch Haenger (137)" test "$R1" -ne 139 -a "$R2" -ne 139 -a "$R1" -ne 134 -a "$R2" -ne 134 -a "$R1" -ne 137 -a "$R2" -ne 137

finish_test
