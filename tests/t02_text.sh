#!/usr/bin/env bash
# t02 - Meilenstein 5.1: Textzeilen A->B, B->A und gleichzeitig (Full-Duplex).
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
have_bin

section "A -> B: eine Zeile"
new_case a2b
printf 'Hallo Welt\n' > "$CD/inA"
: > "$CD/inB"
run_pair "$CD/inA" "$CD/inB"
verify_pair "A->B" "$CD/inA" "$CD/inB"
check "A->B: STDOUT von A leer (B hat nichts gesendet)" is_empty "$CD/A.out"

section "B -> A: eine Zeile"
new_case b2a
: > "$CD/inA"
printf 'Antwort von B\n' > "$CD/inB"
run_pair "$CD/inA" "$CD/inB"
verify_pair "B->A" "$CD/inA" "$CD/inB"
check "B->A: STDOUT von B leer" is_empty "$CD/B.out"

section "Gleichzeitig (Full-Duplex): mehrere Zeilen, je Seite andere"
new_case duplex
printf 'Zeile 1 von A\nZeile 2 von A mit Umlauten aeoeue\n\nLeerzeile davor\nletzte ohne Zeilenende' > "$CD/inA"
printf 'B sagt hallo\n%s\n' "$(printf 'x%.0s' $(seq 1 200))" > "$CD/inB"
run_pair "$CD/inA" "$CD/inB"
verify_pair "duplex" "$CD/inA" "$CD/inB"
check "duplex: STDOUT enthaelt keine Log-Zeilen ([A]/[B]/Statistik)" no_re '^\[[AB]\]|Statistik' "$CD/B.out"
check "duplex: STDERR zeigt Start und Ende (Seite, DDRA)" has_re 'Start Seite A.*DDRA=0x0F' "$CD/A.err"
check "duplex: STDERR B zeigt DDRA=0xF0" has_re 'Start Seite B.*DDRA=0xF0' "$CD/B.err"
check "duplex: STDERR meldet EOF und DONE" has_re 'DONE' "$CD/A.err"

section "Zeilen kommen ohne Verzoegerung an (6.3 Regel 1), STDIN bleibt offen"
new_case live
open_fifo inA 'erste Zeile\n' 20
FA=$FIFO; FAPID=$FIFO_PID
: > "$CD/inB"
start_pair "$FA" "$CD/inB"
if wait_for 'erste Zeile' "$CD/B.out" 15; then t_ok "live: Zeile erreicht B, obwohl STDIN von A noch offen ist"; else t_fail "live: Zeile kam nicht an, solange STDIN offen ist (wartet Link auf Blockende/EOF?)"; fi
check "live: A laeuft noch (kein vorzeitiges Ende)" kill -0 "$PID_A"
kill "$FAPID" 2> /dev/null     # Schreiber beendet -> EOF auf STDIN von A
wait_pair
check "live: danach Exit 0 / 0" test "$RC_A$RC_B" = "00"
printf 'erste Zeile\n' > "$CD/expect"
check "live: Inhalt genau eine Zeile" same_data "$CD/expect" "$CD/B.out"

section "Zeilenweise Eingabe ueber eine Pipe mit Pausen"
new_case slowpipe
mkfifo "$CD/fa"
( for i in 1 2 3 4 5; do printf 'Zeile %d\n' "$i"; sleep 0.3; done ) > "$CD/fa" 2> /dev/null &
BG_PIDS+=($!)
: > "$CD/inB"
run_pair "$CD/fa" "$CD/inB"
printf 'Zeile 1\nZeile 2\nZeile 3\nZeile 4\nZeile 5\n' > "$CD/expect"
check "slowpipe: Exit 0 / 0" test "$RC_A$RC_B" = "00"
check "slowpipe: alle Zeilen, richtige Reihenfolge" same_data "$CD/expect" "$CD/B.out"

finish_test
