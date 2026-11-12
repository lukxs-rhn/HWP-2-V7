#!/usr/bin/env bash
# t04 - Aufruf: falsche/fehlende Seite, unbekannte Parameter -> Exit 1; STDOUT bleibt leer;
#       Konfigurationsdatei und --name=wert.
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
have_bin

# expect_exit erwarteterCode beschreibung args...   (STDIN = /dev/null, kurzer Timeout via Wachhund)
expect_exit() {
    local want=$1 desc=$2
    shift 2
    new_case cli
    clear_sim
    "$BIN" "$@" < /dev/null > "$CD/o.out" 2> "$CD/o.err" &
    local pid=$!
    BG_PIDS+=($pid)
    watchdog "$pid" 10
    wait "$pid"
    local rc=$?
    check "$desc: Exit-Code $want (war $rc)" test "$rc" -eq "$want"
    check "$desc: STDOUT leer" is_empty "$CD/o.out"
    if [ "$want" -eq 1 ]; then
        check "$desc: Fehlermeldung auf STDERR" test -s "$CD/o.err"
    fi
}

section "Exit-Code 1 bei Aufruffehlern"
expect_exit 1 "keine Seite"                  --sim_path="$SIM"
expect_exit 1 "ohne Argumente"
expect_exit 1 "Seite C"                      C --sim_path="$SIM"
expect_exit 1 "Seite klein-c"                c
expect_exit 1 "unbekanntes Argument"         A foo --sim_path="$SIM"
expect_exit 1 "unbekannter Parameter"        A --gibtsnicht=1 --sim_path="$SIM"
expect_exit 1 "Parameter ohne ="             A --t_poll_us --sim_path="$SIM"
expect_exit 1 "ungueltiger Zahlenwert"       A --t_poll_us=abc --sim_path="$SIM"
expect_exit 1 "ungueltiger Gleitkommawert"   A --sim_flip=x --sim_path="$SIM"
expect_exit 1 "max_payload=0"                A --max_payload=0 --sim_path="$SIM"
expect_exit 1 "max_payload=256"              A --max_payload=256 --sim_path="$SIM"
expect_exit 1 "t_ack_chars zu klein"         A --t_ack_chars=10 --sim_path="$SIM"
expect_exit 1 "n_lock=0"                     A --n_lock=0 --sim_path="$SIM"
expect_exit 1 "negative Wartezeit"           A --t_poll_us=-5 --sim_path="$SIM"
expect_exit 1 "Konfigdatei fehlt"            A --config=/nicht/vorhanden.conf --sim_path="$SIM"
expect_exit 1 "--help"                       --help

section "Konfigurationsdatei und Parameter (Namen nicht case-sensitiv, 0x-Zahlen)"
new_case conf
cat > "$CD/ok.conf" <<EOF
# Kommentar
T_POLL_US = $FAST_POLL   # Zeilenkommentar
sim_delay_us = 0
FILL_CHAR = 0x7E
max_payload = 32
EOF
printf 'Konfig-Test\n' > "$CD/inA"
printf 'zurueck\n' > "$CD/inB"
COMMON=("--sim_seed=1")
A_EXTRA=("--config=$CD/ok.conf")
B_EXTRA=("--config=$CD/ok.conf" "--T_ACK_CHARS=0x1D0")
run_pair "$CD/inA" "$CD/inB"
verify_pair "config" "$CD/inA" "$CD/inB"
check "config: Startmeldung zeigt max_payload=32" has_re 'max_payload=32' "$CD/A.err"
check "config: Startmeldung zeigt t_ack_chars=464 auf B" has_re 't_ack_chars=464' "$CD/B.err"

new_case badconf
printf 'max_payload 32\n' > "$CD/bad.conf"
clear_sim
"$BIN" A --config="$CD/bad.conf" --sim_path="$SIM" < /dev/null > "$CD/o.out" 2> "$CD/o.err"
check "Konfigdatei ohne '=': Exit 1" test "$?" -eq 1

section "Kleinere Blockgroesse beidseitig (max_payload=16, 1, 255)"
for mp in 1 16 255; do
    new_case "mp$mp"
    mkdata rand 700 "$CD/inA"
    mkdata pat 500 "$CD/inB"
    COMMON+=("--max_payload=$mp")
    # t_ack_chars muss >= max_frame_chars sein (524 bei 255); Spec 6.6: neu berechnen
    [ "$mp" -gt 64 ] && COMMON+=("--t_ack_chars=1600" "--t_linger_chars=1600")
    run_pair "$CD/inA" "$CD/inB"
    verify_pair "max_payload=$mp" "$CD/inA" "$CD/inB"
done

finish_test
