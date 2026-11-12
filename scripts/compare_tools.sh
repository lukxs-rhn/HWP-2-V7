#!/usr/bin/env bash
# scripts/compare_tools.sh - Meilenstein 5.5: Zeitmessung (bash-Builtin "time") von hwp7 gegen
# scp, netcat und rsync. Ergebnis als Markdown-Tabelle auf STDOUT, Meldungen auf STDERR.
#
#   REMOTE=user@ada-xx bash scripts/compare_tools.sh
#
# Umgebungsvariablen:
#   REMOTE            Zielrechner fuer scp/nc/rsync, Pflicht (ssh ohne Passwort, z. B. Schluessel). "localhost" geht,
#                     wenn dort sshd laeuft.
#   REMOTE_HOST       Name/IP fuer nc (Standard: REMOTE ohne "user@")
#   RDIR              Verzeichnis auf dem Zielrechner (Standard /tmp)
#   SIZE              Bytes fuer scp/nc/rsync (Standard 1048576)
#   RUNS              Wiederholungen je Zeile (Standard 3), Zeit = Mittelwert
#   NC_PORT           Port fuer netcat (Standard 9000)
#   NC_LISTEN         Listener-Befehl auf dem Ziel (Standard: "nc -l -p" bzw. "nc -l" bei OpenBSD-nc)
#   NC_SEND           Sende-Befehl lokal (Standard: "nc -N" bei OpenBSD-nc, sonst "nc -q 0")
#   HWP7_REMOTE_DIR   Verzeichnis mit ./hwp7 auf dem Zielrechner (Seite B). Setzen, um die B15-Zeile zu messen
#                     (lokal laeuft ./hwp7 A, Boards sind per Patchkabel verbunden).
#   HWP7_LOCAL        lokales Binary fuer Seite A (Standard <repo>/hwp7)
#   HWP7_SIZE         Bytes fuer hwp7 (Standard 2048; auf echter Hardware ~25 Byte/s erwartet, siehe PROTOCOL.md 10)
#   HWP7_SIM=1        zusaetzlich Zeile "hwp7 Simulation" (zwei lokale Prozesse mit hwp7_sim), SIZE-Bytes
#
# Wichtig fuer den Vergleich: scp/rsync/nc verschluesseln bzw. nutzen TCP ueber Ethernet, hwp7 laeuft ueber
# die serielle USB-Strecke des B15. Die Zeilen sind nach Bytes/s vergleichbar, nicht nach Zeit.
# Die Zeit enthaelt jeweils den kompletten Vorgang (Verbindungsaufbau, Ende). Dieses Skript ist unter Linux
# gedacht und auf dem Entwicklungs-PC (Windows) nicht ausgefuehrt worden.

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
SIZE=${SIZE:-1048576}
RUNS=${RUNS:-3}
RDIR=${RDIR:-/tmp}
NC_PORT=${NC_PORT:-9000}
HWP7_SIZE=${HWP7_SIZE:-2048}
HWP7_LOCAL=${HWP7_LOCAL:-$ROOT/hwp7}
SIM_BIN=${HWP7_BIN:-$ROOT/hwp7_sim}
SIMFILE=${HWP7_SIM_PATH:-/tmp/hwp7_sim.bin}

WORK=$(mktemp -d "${TMPDIR:-/tmp}/hwp7cmp.XXXXXX")
trap 'rm -rf "$WORK"' EXIT

if [ -z "${REMOTE:-}" ] && [ -z "${HWP7_SIM:-}" ]; then
    echo "FEHLER: REMOTE=user@host setzen (oder HWP7_SIM=1 fuer nur die Simulation)" >&2
    exit 2
fi
REMOTE_HOST=${REMOTE_HOST:-${REMOTE#*@}}

# nc-Variante erkennen (OpenBSD: -N noetig, Listener ohne -p)
if nc -h 2>&1 | grep -q -- '-N'; then
    NC_LISTEN=${NC_LISTEN:-"nc -l"}
    NC_SEND=${NC_SEND:-"nc -N"}
else
    NC_LISTEN=${NC_LISTEN:-"nc -l -p"}
    NC_SEND=${NC_SEND:-"nc -q 0"}
fi

mkfile() { head -c "$2" /dev/urandom > "$1"; }

# timeit befehl args...  -> ELAPSED (Sekunden, bash-time), RCT (Exit-Code des Befehls)
timeit() {
    local TIMEFORMAT=%R
    { time "$@" > /dev/null 2> "$WORK/cmd.err"; RCT=$?; } 2> "$WORK/time.txt"
    ELAPSED=$(tail -n 1 "$WORK/time.txt")
}

remote_sha() { ssh "$REMOTE" "sha256sum < '$1' | cut -d' ' -f1" 2> /dev/null; }
local_sha() { sha256sum < "$1" | cut -d' ' -f1; }

ROWS=()
# measure name bytes file befehl [nachlauf-pruefung: remote-Datei]
# Fuehrt RUNS-mal aus, mittelt die Zeit, prueft die Pruefsumme.
measure() {
    local name=$1 bytes=$2 file=$3 fn=$4 rfile=${5:-} i sum=0 ok=OK want got
    want=$(local_sha "$file")
    echo "[compare] $name: $RUNS Laeufe mit $bytes Byte ..." >&2
    for i in $(seq 1 "$RUNS"); do
        [ -n "$rfile" ] && ssh "$REMOTE" "rm -f '$rfile'" 2> /dev/null
        "${fn}_prep" 2> /dev/null
        timeit "$fn"
        if [ "$RCT" -ne 0 ]; then ok="Exit $RCT"; head -3 "$WORK/cmd.err" >&2; fi
        if [ -n "$rfile" ]; then
            got=$(remote_sha "$rfile")
            [ "$got" = "$want" ] || ok="Pruefsumme"
        fi
        sum=$(awk -v a="$sum" -v b="$ELAPSED" 'BEGIN { printf "%.6f", a + b }')
    done
    ROWS+=("$(awk -v n="$name" -v b="$bytes" -v s="$sum" -v r="$RUNS" -v ok="$ok" 'BEGIN {
        t = s / r; if (t <= 0) t = 0.001;
        printf "| %s | %d | %.2f | %.0f | %s |", n, b, t, b / t, ok }')")
}

noprep() { :; }

# ---------------- scp ----------------
if [ -n "${REMOTE:-}" ]; then
    mkfile "$WORK/big" "$SIZE"
    BIGFILE="$WORK/big"
    scp_run() { scp -q "$BIGFILE" "$REMOTE:$RDIR/cmp.scp"; }
    scp_run_prep() { :; }
    rsync_run() { rsync -q --inplace -e ssh "$BIGFILE" "$REMOTE:$RDIR/cmp.rsync"; }
    rsync_run_prep() { :; }
    nc_run_prep() {
        ssh "$REMOTE" "$NC_LISTEN $NC_PORT > '$RDIR/cmp.nc'" &
        NC_LISTENER=$!
        sleep 1       # Listener bereit (nicht in der Messung)
    }
    nc_run() { $NC_SEND "$REMOTE_HOST" "$NC_PORT" < "$BIGFILE"; wait "$NC_LISTENER"; }

    command -v scp > /dev/null && measure "scp" "$SIZE" "$BIGFILE" scp_run "$RDIR/cmp.scp" || echo "scp fehlt" >&2
    command -v nc > /dev/null && measure "netcat" "$SIZE" "$BIGFILE" nc_run "$RDIR/cmp.nc" || echo "nc fehlt" >&2
    command -v rsync > /dev/null && measure "rsync (ssh)" "$SIZE" "$BIGFILE" rsync_run "$RDIR/cmp.rsync" || echo "rsync fehlt" >&2
    ssh "$REMOTE" "rm -f '$RDIR/cmp.scp' '$RDIR/cmp.nc' '$RDIR/cmp.rsync'" 2> /dev/null
fi

# ---------------- hwp7 auf den B15-Boards ----------------
if [ -n "${REMOTE:-}" ] && [ -n "${HWP7_REMOTE_DIR:-}" ] && [ -x "$HWP7_LOCAL" ]; then
    mkfile "$WORK/hwpfile" "$HWP7_SIZE"
    HWPFILE="$WORK/hwpfile"
    hwp_run_prep() {
        ssh "$REMOTE" "cd '$HWP7_REMOTE_DIR' && ./hwp7 B < /dev/null > '$RDIR/cmp.hwp7' 2> '$RDIR/cmp.hwp7.err'" &
        HWP_REMOTE_PID=$!
        sleep 1
    }
    hwp_run() { "$HWP7_LOCAL" A < "$HWPFILE" > /dev/null 2> "$WORK/hwp7.A.err"; local rc=$?; wait "$HWP_REMOTE_PID"; return $rc; }
    measure "hwp7 (B15, A->B)" "$HWP7_SIZE" "$HWPFILE" hwp_run "$RDIR/cmp.hwp7"
    ssh "$REMOTE" "rm -f '$RDIR/cmp.hwp7' '$RDIR/cmp.hwp7.err'" 2> /dev/null
elif [ -n "${HWP7_REMOTE_DIR:-}" ]; then
    echo "[compare] hwp7-Zeile uebersprungen: $HWP7_LOCAL nicht vorhanden/ausfuehrbar" >&2
fi

# ---------------- hwp7 Simulation (zwei lokale Prozesse) ----------------
if [ -n "${HWP7_SIM:-}" ] && [ -x "$SIM_BIN" ]; then
    mkfile "$WORK/simfile" "$SIZE"
    SIMDATA="$WORK/simfile"
    sim_run_prep() { rm -f "$SIMFILE"; }
    sim_run() {
        "$SIM_BIN" B --sim_path="$SIMFILE" --sim_delay_us=0 < /dev/null > "$WORK/sim.out" 2> /dev/null &
        local pb=$!
        "$SIM_BIN" A --sim_path="$SIMFILE" --sim_delay_us=0 < "$SIMDATA" > /dev/null 2> /dev/null
        local rc=$?
        wait "$pb"
        return $rc
    }
    echo "[compare] hwp7 Simulation: $RUNS Laeufe mit $SIZE Byte ..." >&2
    sum=0; ok=OK
    for i in $(seq 1 "$RUNS"); do
        sim_run_prep
        timeit sim_run
        [ "$RCT" -eq 0 ] || ok="Exit $RCT"
        cmp -s "$SIMDATA" "$WORK/sim.out" || ok="Pruefsumme"
        sum=$(awk -v a="$sum" -v b="$ELAPSED" 'BEGIN { printf "%.6f", a + b }')
    done
    ROWS+=("$(awk -v n="hwp7 Simulation (A->B)" -v b="$SIZE" -v s="$sum" -v r="$RUNS" -v ok="$ok" 'BEGIN {
        t = s / r; if (t <= 0) t = 0.001; printf "| %s | %d | %.2f | %.0f | %s |", n, b, t, b / t, ok }')")
fi

echo "| Werkzeug | Bytes | Zeit (s, Mittel aus $RUNS) | Bytes/s | Pruefsumme |"
echo "|---|---:|---:|---:|---|"
for r in "${ROWS[@]}"; do echo "$r"; done
