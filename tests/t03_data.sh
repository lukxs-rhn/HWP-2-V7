#!/usr/bin/env bash
# t03 - Meilenstein 5.3: grosse Dateien in Bloecken, binaer, Grenzen (0/1/63/64/65 Byte), leere Eingabe.
# Beide Richtungen gleichzeitig, Vergleich per cmp UND sha256sum, STDOUT enthaelt nur Nutzdaten.
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
have_bin

# run_case name artA groesseA artB groesseB
run_case() {
    local name=$1
    new_case "$name"
    mkdata "$2" "$3" "$CD/inA"
    mkdata "$4" "$5" "$CD/inB"
    run_pair "$CD/inA" "$CD/inB"
    verify_pair "$name ($2 $3 B / $4 $5 B)" "$CD/inA" "$CD/inB"
    check "$name: kein Timeout" test "$RC_A" -ne 137 -a "$RC_B" -ne 137
}

section "Leere Eingabe und Blockgrenzen (gleichzeitig in beide Richtungen)"
run_case leer_leer      rand 0   rand 0
run_case ein_byte_a     rand 1   rand 0
run_case ein_byte_b     rand 0   rand 1
run_case ein_byte_beide rand 1   rand 1
run_case grenze_63_64   rand 63  rand 64
run_case grenze_64_65   rand 64  rand 65
run_case grenze_65_63   rand 65  rand 63
run_case grenze_127_128 rand 127 rand 128
run_case grenze_129     rand 129 rand 129
run_case grenze_192     rand 192 rand 193

section "1 kB Text und Binaer"
run_case kb_text  text 1024 text 1024
run_case kb_rand  rand 1024 rand 1024
run_case kb_pat   pat  1024 ramp 1024

section "Stuffing-kritische Daten (0x7E / 0x7D / 0x00 / alle 256 Werte)"
run_case pat_je_rich   pat  4096 pat  4096
run_case nur_7e        f7e  300  f7e  300
run_case nur_7d        f7d  300  f7d  300
run_case nullen        zero 2000 zero 2000
run_case ramp_gemischt ramp 3000 pat  777

section "Asymmetrisch (nur eine Richtung gross)"
run_case a_gross_b_leer rand 20000 rand 0
run_case b_gross_a_leer rand 0     rand 20000

section "Gross: $BIG Byte Zufall + $BIG Byte Binaermuster, beide Richtungen gleichzeitig"
run_case gross rand "$BIG" pat "$BIG"
check "gross: STDERR enthaelt Statistik" has_re 'Statistik: gesendet' "$CD/A.err"
check "gross: ohne Fehlerinjektion keine Wiederholungen" test "$(count_re 'Wiederholung: ' "$CD/A.err")" -eq 0 -a "$(count_re 'Wiederholung: ' "$CD/B.err")" -eq 0

section "Gross, Text"
run_case gross_text text "$BIG" text "$BIG"

section "STDOUT nur Nutzdaten: Textinhalt ohne Logzeilen, STDERR getrennt"
new_case sauber
printf 'Nutzdaten ohne Log\n' > "$CD/inA"
printf 'noch eine Zeile\n' > "$CD/inB"
COMMON+=("--verbose=2")                # Debug-Meldungen pro Rahmen: trotzdem nichts auf STDOUT
run_pair "$CD/inA" "$CD/inB"
verify_pair "verbose=2" "$CD/inA" "$CD/inB"
check "verbose=2: STDERR hat Debug-Zeilen" has_re 'ACK gesendet|DATA SEQ' "$CD/A.err"
check "verbose=2: STDOUT A ohne Log" no_re '\[[AB]\]|ACK|Statistik|DONE' "$CD/A.out"

new_case stderr_null
printf 'mit 2>/dev/null\n' > "$CD/inA"
printf 'auch\n' > "$CD/inB"
clear_sim
"$BIN" A --sim_path="$SIM" "${COMMON[@]}" < "$CD/inA" > "$CD/A.out" 2> /dev/null &
PID_A=$!; BG_PIDS+=($PID_A); watchdog "$PID_A" "$T"
"$BIN" B --sim_path="$SIM" "${COMMON[@]}" < "$CD/inB" > "$CD/B.out" 2> /dev/null &
PID_B=$!; BG_PIDS+=($PID_B); watchdog "$PID_B" "$T"
wait_pair
check "STDERR nach /dev/null: Exit 0 / 0" test "$RC_A$RC_B" = "00"
check "STDERR nach /dev/null: Daten A->B" same_data "$CD/inA" "$CD/B.out"
check "STDERR nach /dev/null: Daten B->A" same_data "$CD/inB" "$CD/A.out"

section "STDIN aus Pipe (cat | hwp7), nicht aus Datei"
new_case pipe
mkdata rand 5000 "$CD/inA"
mkdata pat 3000 "$CD/inB"
mkfifo "$CD/fa" "$CD/fb"
cat "$CD/inA" > "$CD/fa" &
BG_PIDS+=($!)
cat "$CD/inB" > "$CD/fb" &
BG_PIDS+=($!)
run_pair "$CD/fa" "$CD/fb"
verify_pair "pipe" "$CD/inA" "$CD/inB"

section "STDOUT als Pipe (langsamer Leser)"
new_case slowreader
mkdata rand 3000 "$CD/inA"
mkdata rand 3000 "$CD/inB"
clear_sim
launch A "$CD/inA" A "${COMMON[@]}"; PID_A=$LAUNCHED
# B schreibt in eine Pipe zu einem Leser, der erst verzoegert liest
mkfifo "$CD/outB"
( sleep 1; cat "$CD/outB" > "$CD/B.piped" ) &
BG_PIDS+=($!)
"$BIN" B --sim_path="$SIM" "${COMMON[@]}" < "$CD/inB" > "$CD/outB" 2> "$CD/B.err" &
PID_B=$!; BG_PIDS+=($PID_B); watchdog "$PID_B" "$T"
wait_pair
sleep 0.5
check "slowreader: Exit 0 / 0" test "$RC_A$RC_B" = "00"
check "slowreader: Daten A->B ueber Pipe" same_data "$CD/inA" "$CD/B.piped"
check "slowreader: Daten B->A" same_data "$CD/inB" "$CD/A.out"

finish_test
