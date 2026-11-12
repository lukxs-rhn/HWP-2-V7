# HWP Versuch 7 – Synchrone Full-Duplex-Übertragung mit ARQ

## Projektziel
Netcat-artiges Programm: liest STDIN, überträgt die Daten synchron (mit Takt) über
PortA eines B15-Boards an die Gegenseite und schreibt Empfangenes auf STDOUT.
Beide Richtungen gleichzeitig (Full-Duplex), blockweise mit Prüfsumme und
Wiederholung fehlerhafter Blöcke (ARQ). Die Spezifikation steht in `PROTOCOL.md`,
sie ist verbindlich.

## Aufbau
- Zwei B15-Boards, jedes an einem eigenen PC (ada-Paar), jeweils an `/dev/ttyUSB0`.
- Verbindung: 8-adriges Patchkabel zwischen PortA der beiden Boards.
- Pro Richtung 4 Leitungen: 1 Takt + 3 Daten.
- Auf beiden PCs läuft **dasselbe Programm**, nur mit unterschiedlicher Seite:
  `./hwp7 A` bzw. `./hwp7 B` (Details zur Pinbelegung in `PROTOCOL.md`).

## Harte Regeln
- STDOUT enthält ausschließlich empfangene Nutzdaten (binär sauber), alles andere auf STDERR.
- Genau ein Thread greift auf das B15 zu (B15-API ist nicht threadsicher).
- Keine Burst-Zugriffe, Wartezeiten über Konstanten einstellbar, stabil vor schnell.
- Keine Implementierung, die `PROTOCOL.md` widerspricht. Abweichungen werden gemeldet,
  nicht stillschweigend eingebaut.
- Alles muss in der Abnahme erklärbar sein: Designentscheidungen kurz begründen.

## Build
```
make          # hwp7     – echtes B15 (Laborrechner, -lb15fdrv)
make sim      # hwp7_sim – Simulation, zwei Prozesse auf einem Linux-Rechner
make test     # Simulationstests (tests/run_all.sh)
```
Aufruf: `./hwp7 A [--name=wert ...] [--config=datei]`. **Jede Konstante aus
PROTOCOL.md Abschnitt 8 ist zur Laufzeit einstellbar** (`src/common/config.hpp`),
ebenso die Simulations-/Fehlerinjektionsparameter `sim_*`.

Hinweis Entwicklungsrechner: Dieser Windows-PC hat über msys2 ein g++
(`C:\msys64\ucrt64\bin`), aber kein WSL und kein `poll.h`/`sys/mman.h`. Damit lassen sich
`-fsyntax-only`-Prüfungen und die Unit-Tests (`tests/unit_frame.cpp`, `tests/unit_phy.cpp`)
bauen, `hwp7_sim` und die Integrationstests (`make test`) brauchen aber Linux (Laborrechner
oder VM). Code nur mit POSIX-Mitteln, die auf Linux sicher vorhanden sind.

## Ordnerstruktur und Zuständigkeiten (verbindlich)
```
CLAUDE.md, Makefile                  Lead
PROTOCOL.md                          protocol-architect (Änderungen nur nach Freigabe)
src/main.cpp                         Lead – Hauptschleife: phy.step(); link.step();
src/common/  config, log, ringbuf,   Lead – gemeinsame Basis; neue Konfig-Schlüssel beim Lead anfordern
             exitcodes
src/phy/port.hpp, phy.hpp (public)   Lead – Schnittstellenvertrag
src/phy/phy.cpp, port_b15.cpp,       b15-phy (darf private-Teil von phy.hpp gestalten)
        port_sim.cpp
src/link/link.hpp (public)           Lead – Schnittstellenvertrag
src/link/link.cpp, frame.*, crc16.*  link-arq (darf private-Teil von link.hpp gestalten)
tests/, scripts/                     tester
docs/ERKLAERUNG.md                   explainer
```
Schnittstellen: `Port` (Hardware-Abstraktion, `src/phy/port.hpp`) → `Phy` (Layer 1,
`src/phy/phy.hpp`) → `Link` (Layer 2/3, `src/link/link.hpp`). Ein einziger Thread.
Wer eine Änderung an einer Schnittstelle braucht, meldet sie, statt sie selbst einzubauen.

## Vorgehen / Meilensteine
1. `PROTOCOL.md` erstellen → Freigabe durch Lukas
2. Schnittstelle Layer 1 ↔ Layer 2/3 festlegen, Dateien zuteilen
3. b15-phy und link-arq implementieren parallel
4. tester prüft in der Simulation, Bugs beheben bis alles grün
5. explainer aktualisiert `docs/ERKLAERUNG.md`

Meilensteine: 5.1 Textzeilen → 5.2 Prüfsumme → 5.3 große Dateien in Blöcken
→ 5.4 Wiederholung fehlerhafter Blöcke → 5.5 Benchmark-Skript.
Nach jedem Meilenstein: Tests, Git-Commit, kurze Zusammenfassung.
