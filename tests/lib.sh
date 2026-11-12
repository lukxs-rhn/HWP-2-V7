#!/usr/bin/env bash
# tests/lib.sh - gemeinsame Hilfsfunktionen fuer die Simulationstests (HWP Versuch 7).
# Wird von den Testskripten tests/t*.sh per "source" eingebunden. Nur Linux/POSIX-Werkzeuge:
# bash, cmp, sha256sum, od, mkfifo, head, seq, grep, awk.
#
# Umgebungsvariablen:
#   HWP7_BIN        Pfad zum Simulationsbinary (Standard: <repo>/hwp7_sim)
#   HWP7_SIM_PATH   gemeinsame Simulationsdatei (Standard: /tmp/hwp7_sim.bin)
#   HWP7_POLL_US    t_poll_us fuer schnelle Tests (Standard: 0 bei >= 2 Kernen, sonst 20)
#   HWP7_BIG        Groesse der "grossen" Datei in Byte (Standard: 100000)
#   HWP7_FAULT_BYTES Datenmenge je Richtung bei Fehlerinjektion (Standard: 4096)
#   HWP7_TIMEOUT    Timeout je Programmlauf in Sekunden (Standard: 120)

TESTS_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$TESTS_DIR/.." && pwd)
BIN=${HWP7_BIN:-$ROOT/hwp7_sim}
SIM=${HWP7_SIM_PATH:-/tmp/hwp7_sim.bin}
CXX=${CXX:-g++}
BIG=${HWP7_BIG:-100000}
FAULT_BYTES=${HWP7_FAULT_BYTES:-4096}
T=${HWP7_TIMEOUT:-120}

if [ -n "${HWP7_POLL_US:-}" ]; then
    FAST_POLL=$HWP7_POLL_US
elif [ "$(nproc 2>/dev/null || echo 1)" -ge 2 ]; then
    FAST_POLL=0
else
    FAST_POLL=20      # ein Kern: Warteschleifen muessen die CPU abgeben, sonst ist Ping-Pong extrem langsam
fi

PASS=0
FAIL=0
WORK=$(mktemp -d "${TMPDIR:-/tmp}/hwp7test.XXXXXX")
BG_PIDS=()
CD=$WORK

cleanup() {
    local p
    for p in "${BG_PIDS[@]}"; do kill -9 "$p" 2>/dev/null; done
    rm -rf "$WORK"
}
trap cleanup EXIT

# ------------------------------------------------------------------ Ausgabe und Pruefungen
t_ok()   { PASS=$((PASS + 1)); echo "  ok   - $1"; }
t_fail() { FAIL=$((FAIL + 1)); echo "  FAIL - $1"; }
# check "Beschreibung" befehl args...   (Befehl muss Exit 0 liefern)
check() {
    local d=$1
    shift
    if "$@"; then t_ok "$d"; else t_fail "$d"; fi
}
section() { echo "== $* =="; }
finish_test() {
    echo "  Ergebnis: $PASS bestanden, $FAIL fehlgeschlagen"
    [ "$FAIL" -eq 0 ]
}

have_bin() {
    if [ ! -x "$BIN" ]; then
        echo "FEHLER: $BIN nicht vorhanden (make sim)" >&2
        exit 2
    fi
}

sha_of() { sha256sum < "$1" | cut -d' ' -f1; }
sha_eq() { [ "$(sha_of "$1")" = "$(sha_of "$2")" ]; }
# Gleichheit per cmp UND sha256sum (beides ausgeben, falls verschieden)
same_data() {
    local a=$1 b=$2
    if cmp -s "$a" "$b" && sha_eq "$a" "$b"; then return 0; fi
    echo "      Unterschied: $(wc -c < "$a") Byte erwartet, $(wc -c < "$b") Byte erhalten" >&2
    return 1
}
is_empty()  { [ ! -s "$1" ]; }
count_re()  { local n; n=$(grep -c -E "$1" "$2" 2>/dev/null); echo "${n:-0}"; }
has_re()    { grep -q -E "$1" "$2"; }
no_re()     { ! grep -q -E "$1" "$2"; }
rc_is()     { [ "$1" -eq "$2" ]; }

# ------------------------------------------------------------------ Testdaten
# mkdata art groesse datei   (art: rand | pat | zero | text | f7e | f7d | ramp)
mkdata() {
    local kind=$1 n=$2 f=$3
    case $kind in
        rand) head -c "$n" /dev/urandom > "$f" ;;
        zero) head -c "$n" /dev/zero > "$f" ;;
        text) seq 1 $((n / 8 + 2)) | sed 's/^/Zeile /' | head -c "$n" > "$f" ;;
        pat)  _repeat "$f" "$n" '\176\175\000\377\175\176\176\175\000\000\175' ;;   # 7E 7D 00 FF ...
        f7e)  _repeat "$f" "$n" '\176' ;;
        f7d)  _repeat "$f" "$n" '\175' ;;
        ramp) _repeat "$f" "$n" "$(printf '\\%03o' $(seq 0 255))" ;;
        *) echo "mkdata: unbekannte Art $kind" >&2; return 1 ;;
    esac
}
# Muster (printf-Format) durch Verdoppeln auf n Byte bringen (schnell, auch fuer 100 KB)
_repeat() {
    local f=$1 n=$2 fmt=$3
    if [ "$n" -eq 0 ]; then : > "$f"; return; fi
    printf "$fmt" > "$f.seed"
    cp "$f.seed" "$f.cur"
    while [ "$(wc -c < "$f.cur")" -lt "$n" ]; do
        cat "$f.cur" "$f.cur" > "$f.nxt"
        mv "$f.nxt" "$f.cur"
    done
    head -c "$n" "$f.cur" > "$f"
    rm -f "$f.seed" "$f.cur"
}

# ------------------------------------------------------------------ Programmstart
# Gemeinsame Parameter fuer schnelle Laeufe ohne kuenstliche Portverzoegerung.
COMMON=("--sim_delay_us=0" "--t_poll_us=$FAST_POLL" "--sim_seed=1")
A_EXTRA=()
B_EXTRA=()
PID_A=
PID_B=
RC_A=
RC_B=

new_case() {   # new_case name -> eigenes Ausgabeverzeichnis, Standardwerte
    CD="$WORK/$1"
    rm -rf "$CD"
    mkdir -p "$CD"
    COMMON=("--sim_delay_us=0" "--t_poll_us=$FAST_POLL" "--sim_seed=1")
    A_EXTRA=()
    B_EXTRA=()
    KEEP_SIM=0
    ORDER=AB
}

# Wachhund: killt das Programm nach $T Sekunden hart (RC 137 = Timeout).
# Ausgaben nach /dev/null, damit ein liegengebliebenes "sleep" keine Pipes offen haelt.
watchdog() {
    local pid=$1 secs=$2
    ( sleep "$secs"; kill -9 "$pid" ) > /dev/null 2>&1 &
    BG_PIDS+=($!)
}

# launch seite eingabedatei name args...   -> $LAUNCHED (PID); Ausgaben nach $CD/name.out/.err
launch() {
    local side=$1 in=$2 name=$3
    shift 3
    "$BIN" "$side" --sim_path="$SIM" "$@" < "$in" > "$CD/$name.out" 2> "$CD/$name.err" &
    LAUNCHED=$!
    BG_PIDS+=($LAUNCHED)
    watchdog "$LAUNCHED" "$T"
}

clear_sim() { [ "${KEEP_SIM:-0}" = 1 ] || rm -f "$SIM"; }

# start_pair eingabeA eingabeB : startet beide Seiten (ORDER=AB oder BA), wartet nicht.
start_pair() {
    clear_sim
    if [ "${ORDER:-AB}" = "BA" ]; then
        launch B "$2" B "${COMMON[@]}" "${B_EXTRA[@]}"; PID_B=$LAUNCHED
        sleep "${ORDER_GAP:-0.3}"
        launch A "$1" A "${COMMON[@]}" "${A_EXTRA[@]}"; PID_A=$LAUNCHED
    else
        launch A "$1" A "${COMMON[@]}" "${A_EXTRA[@]}"; PID_A=$LAUNCHED
        [ -n "${ORDER_GAP:-}" ] && sleep "$ORDER_GAP"
        launch B "$2" B "${COMMON[@]}" "${B_EXTRA[@]}"; PID_B=$LAUNCHED
    fi
}
wait_pair() {
    wait "$PID_A"; RC_A=$?
    wait "$PID_B"; RC_B=$?
}
run_pair() { start_pair "$1" "$2"; wait_pair; }

# Wartet, bis eine Datei ein Muster enthaelt (max. $3 Sekunden). 0 = gefunden.
wait_for() {
    local re=$1 f=$2 secs=${3:-20} i=0
    while [ $i -lt $((secs * 10)) ]; do
        grep -q -E "$re" "$f" 2>/dev/null && return 0
        sleep 0.1
        i=$((i + 1))
    done
    return 1
}

# Haelt eine FIFO offen: Schreiber gibt $2 (printf-Format) aus und wartet dann $3 s (Standard 120).
# Ergebnis: FIFO-Pfad in $FIFO, Schreiber-PID in $FIFO_PID (kill beendet auch das sleep).
open_fifo() {
    FIFO="$CD/$1.fifo"
    mkfifo "$FIFO"
    ( printf "$2"; exec sleep "${3:-120}" ) > "$FIFO" 2> /dev/null &
    FIFO_PID=$!
    BG_PIDS+=($FIFO_PID)
}

# Zustand der Simulationsdatei: "ddrA ddrB portA portB" (4 Byte, siehe port_sim.cpp SimShared)
sim_state() { od -An -tu1 -v -N4 "$SIM" | tr -s ' ' | sed 's/^ //'; }
slot_zero() {  # slot_zero A|B : DDRA und PORTA dieser Seite sind 0 (Port frei)
    local st
    st=$(sim_state)
    set -- $st "$1"
    if [ "$5" = A ]; then [ "$1" = 0 ] && [ "$3" = 0 ]; else [ "$2" = 0 ] && [ "$4" = 0 ]; fi
}

# Alle STDERR-Zeilen muessen mit "[A] " bzw. "[B] " beginnen (PROTOCOL.md 7.6)
stderr_prefixed() { ! grep -v -E '^\[[AB]\] ' "$1" | grep -q .; }

# Standardpruefung nach einem Paarlauf: Exit 0, Daten identisch (cmp + sha256), STDOUT sauber.
verify_pair() {  # verify_pair label quelleA quelleB
    local l=$1 sa=$2 sb=$3
    check "$l: Exit-Code A == 0" rc_is "$RC_A" 0
    check "$l: Exit-Code B == 0" rc_is "$RC_B" 0
    check "$l: A->B identisch (cmp+sha256)" same_data "$sa" "$CD/B.out"
    check "$l: B->A identisch (cmp+sha256)" same_data "$sb" "$CD/A.out"
    check "$l: STDERR A nur mit [A]-Praefix" stderr_prefixed "$CD/A.err"
    check "$l: STDERR B nur mit [B]-Praefix" stderr_prefixed "$CD/B.err"
}
