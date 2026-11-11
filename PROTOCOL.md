# PROTOCOL.md – HWP Versuch 7: Synchrone Full-Duplex-Übertragung mit ARQ

Status: **v1, freigegeben (2026-11-11).** Diese Datei ist verbindlich (siehe `CLAUDE.md`).
Alle Konstanten aus Abschnitt 8 sind zur Laufzeit einstellbar (`--name=wert`), damit
Varianten ohne Codeänderung ausprobiert werden können.

---

## 0. Kernentscheidungen

| Entscheidung | Wahl | Begründung |
|---|---|---|
| Nibble-Aufteilung | Seite A sendet auf PA0–PA3, Seite B auf PA4–PA7 | Patchkabel ist 1:1, also muss der Sende-Nibble der einen Seite der Empfangs-Nibble der anderen sein. |
| Takt-Handshake | Ping-Pong über die beiden Taktleitungen: A ist dran, wenn CLK_A = CLK_B, B ist dran, wenn CLK_A ≠ CLK_B | Der Sender kann den Empfänger nicht überholen, egal wie langsam USB oder der PC gerade ist. Es braucht keine Zeitannahme und keine zusätzliche Leitung, und das Verfahren stabilisiert sich nach Störungen von selbst. |
| Schreibreihenfolge | Pro Symbol 2 Schreibzugriffe: erst die Daten (Takt bleibt), dann den Takt umschalten | Wenn der Takt umschaltet, liegen die Daten schon mindestens einen USB-Zugriff lang stabil an. Ein Lesevorgang, der auf die Flanke fällt, kann daher keine halb geänderten Daten sehen. |
| Rahmensynchronisation | Das Sync-Bit F (MSB des 1. Symbols) wechselt von Zeichen zu Zeichen (0,1,0,1 …), der Empfänger rastet nach 8 Wechseln in Folge ein | Mit nur 1 Bit pro Zeichen lässt sich die Zeichengrenze nur über ein Muster finden. Ein Wechselmuster wird schnell erkannt und lässt sich sicher prüfen. |
| Rahmenbegrenzung | HDLC/PPP-Byte-Stuffing: Flag 0x7E, Escape 0x7D, maskiertes Byte = Byte XOR 0x20 | Nach jedem Fehler setzt der Empfänger am nächsten Flag wieder auf. Ein kaputtes Längenfeld kann so nicht dazu führen, dass der Empfänger falsch weiterliest. |
| Leerlauf / Füllzeichen | 0x7E (Flag) | Mehrere Flags hintereinander sind gültig. Außerdem verhindert dieses Bitmuster im Leerlauf ein falsches Einrasten der Zeichensynchronisation (Abschnitt 4.4). |
| Prüfsumme | CRC-16/IBM-3740 („CCITT-FALSE“): Poly 0x1021, Init 0xFFFF, keine Reflexion, XorOut 0, Prüfwert 0x29B1 | Hammingdistanz 4 für Rahmen dieser Größe, erkennt alle Bündelfehler ≤ 16 Bit und alle ungeraden Fehlerzahlen. Wird MSB-zuerst berechnet und ist darum leicht zu erklären. |
| Maximale Nutzlast | 64 Byte pro Block | Ein voller Block dauert geschätzt ~3 s auf der Leitung, eine Wiederholung bleibt also billig. Die Länge passt in 1 Byte, die Puffer bleiben klein, und der Overhead liegt bei rund 10 %. |
| ARQ-Verfahren | Stop-and-Wait je Richtung, 8-Bit-Sequenznummer | Einfach, nachweislich korrekt und gut erklärbar. Schneller wäre ein Fenster, aber laut Vorgabe gilt stabil vor schnell. |
| ACK/NAK | Eigene kurze ACK/NAK-Rahmen mit Vorrang, zusätzlich ein kumulatives ACK-Feld in jedem Rahmen (huckepack) | Ein eigener Rahmen bestätigt schnell. Das Huckepack-Feld liefert die Bestätigung doppelt, falls ein ACK-Rahmen verloren geht. |
| Zeitbasis für Timeouts | Gezählte gesendete Zeichen statt Millisekunden (außer Watchdogs) | Wegen des Ping-Pong-Verfahrens laufen beide Seiten exakt gleich schnell. Ein Timeout in Zeichen hängt daher nicht davon ab, wie schnell USB gerade ist. |
| Ende | EOF-Rahmen je Richtung plus DONE-Bit; Beenden, wenn beide Richtungen fertig sind (mit Nachlauf und Fallback bei Stillstand) | Funktioniert auch bei leerer Eingabe. Geht ein letztes ACK verloren, bleibt die Gegenseite deshalb nicht hängen. |

---

## 1. Überblick und Schichten

```
STDIN ──► Layer 2/3 (link): Blöcke, CRC, Byte-Stuffing, ARQ, EOF ──► Byte-Strom
                                                                       │
Layer 1 (phy): Byte → 9-Bit-Zeichen → 3 Symbole → PortA, Ping-Pong-Takt ◄┘
                    ▲                                    │
                    └──────── 8-adriges Patchkabel ──────┘ (Gegenseite)
STDOUT ◄── Layer 2/3 ◄── Byte-Strom + Ereignis „Sync verloren“ ◄── Layer 1
```

- Auf beiden PCs läuft dasselbe Programm, die Seite wird per Parameter gewählt: `./hwp7 A` bzw. `./hwp7 B`.
- **Layer 1** überträgt in beiden Richtungen gleichzeitig einen Strom von 8-Bit-Zeichen. Er weiß nichts von Rahmen. Einzige Ausnahme ist das Füllzeichen 0x7E, das Layer 1 sendet, wenn nichts zu senden ist.
- **Layer 2/3** baut daraus gesicherte Blöcke mit Wiederholung.
- Genau ein Thread greift auf das B15 zu (B15-API ist nicht threadsicher). Senden und Empfangen laufen in derselben Schleife.

---

## 2. Pinbelegung

### 2.1 Zuordnung im Nibble

Jede Richtung belegt einen Nibble (4 Bit). Die Position im Nibble ist auf beiden Seiten gleich:

| Bit im Nibble | Funktion |
|---|---|
| 0 | D0 (LSB des Symbols) |
| 1 | D1 |
| 2 | D2 (MSB des Symbols) |
| 3 | CLK (Takt) |

Begründung: Weil die Bitposition im Nibble gleich ist, unterscheiden sich die beiden Seiten
nur um einen Shift von 4. Das gibt eine einzige Codestelle und eine übersichtliche Belegung am Logic Analyser.

### 2.2 Belegung beider Seiten

| PortA-Pin | Seite A | Seite B | Leitung im Kabel (1:1) |
|---|---|---|---|
| PA0 | **Ausgang** D0 (A→B) | Eingang D0 (A→B) | Ader 1 |
| PA1 | **Ausgang** D1 (A→B) | Eingang D1 (A→B) | Ader 2 |
| PA2 | **Ausgang** D2 (A→B) | Eingang D2 (A→B) | Ader 3 |
| PA3 | **Ausgang** CLK_A | Eingang CLK_A | Ader 4 |
| PA4 | Eingang D0 (B→A) | **Ausgang** D0 (B→A) | Ader 5 |
| PA5 | Eingang D1 (B→A) | **Ausgang** D1 (B→A) | Ader 6 |
| PA6 | Eingang D2 (B→A) | **Ausgang** D2 (B→A) | Ader 7 |
| PA7 | Eingang CLK_B | **Ausgang** CLK_B | Ader 8 |

### 2.3 Registerwerte

| | Seite A | Seite B |
|---|---|---|
| `DDRA` | `0x0F` (PA0–PA3 Ausgang) | `0xF0` (PA4–PA7 Ausgang) |
| Sende-Nibble | Bits 0–3 | Bits 4–7 |
| Empfangs-Nibble | Bits 4–7 | Bits 0–3 |
| geschriebener `PORTA`-Wert | `0xF0 \| (CLK<<3) \| sym` | `0x0F \| (CLK<<7) \| (sym<<4)` |
| empfangenes Symbol aus `PINA` | `(PINA >> 4) & 0x07`, CLK = Bit 7 | `PINA & 0x07`, CLK = Bit 3 |

**Pull-ups auf den Eingängen:** In `PORTA` werden die Bits des Empfangs-Nibbles immer auf 1 geschrieben,
das schaltet die internen Pull-ups des AVR ein. Begründung: Läuft die Gegenseite nicht oder ist das Kabel
gezogen, liest man dann stabil `1111` statt eines offenen Eingangs. Ein offener Eingang würde zufällige
Taktwechsel erzeugen. Mit Pull-up bleibt der Ping-Pong-Takt einfach stehen (Abschnitt 3.6). Ein treibender
Ausgang der Gegenseite setzt sich gegen den Pull-up durch.

**Reihenfolge beim Start:** erst `PORTA` mit Ruhewert schreiben (CLK = 0, sym = 0, Pull-ups an), dann `DDRA` setzen.
Danach `PINA` einmal lesen. **Beim Beenden** (auch bei Ctrl+C): `DDRA = 0x00`, `PORTA = 0x00`. Damit sind
alle Pins wieder hochohmig und der Port ist freigegeben (Reset-Zustand).

**Warnung bei falscher Seitenwahl:** Werden beide Boards mit derselben Seite gestartet, treiben Ausgänge gegen Ausgänge.
Empfehlung (Plausibilitätsprüfung): Vor dem Setzen von `DDRA` mit `DDRA = 0` und Pull-ups `PINA` lesen.
Ist dabei der eigene CLK-Pin 0, treibt ihn offenbar schon jemand. Dann mit Fehlermeldung abbrechen.
Außerdem schreibt das Programm Seite und DDRA-Wert beim Start auf STDERR.

---

## 3. Timing und Takt-Handshake (Layer 1)

### 3.1 Problem

- Jeder B15-Zugriff (`setRegister`, `getRegister`) läuft über USB-seriell und dauert grob ~1 ms.
  Die Dauer schwankt, weil Betriebssystem, USB-Polling und Last auf dem anderen PC mitspielen.
- Ein Taktwechsel ist nur ein Pegelwechsel. Wechselt der Sender den Takt **zweimal**, bevor der Empfänger
  einmal liest, sieht der Empfänger wieder den alten Pegel und verliert zwei Symbole, ohne es zu merken.
- Eine reine Mindesthaltezeit („Sender wartet x ms“) setzt eine Obergrenze für die Schleifendauer des
  Empfängers voraus. Diese Obergrenze gibt es bei USB unter Linux nicht. **Deshalb wird Flusskontrolle per Handshake verwendet.**

### 3.2 Handshake-Regel (Ping-Pong)

Jede Seite kennt ihren eigenen Takt `CLK_own` als internen Zustand (nicht zurückgelesen) und liest
den fremden Takt `CLK_rx` aus `PINA`.

- **Seite A ist am Zug**, wenn `CLK_own == CLK_rx`.
- **Seite B ist am Zug**, wenn `CLK_own != CLK_rx`.

Bei jedem beliebigen Leitungszustand ist **genau eine** Seite am Zug. Ein Zug besteht aus:

1. **Empfangen:** Das Symbol `sym_rx` stammt aus *demselben* `PINA`-Lesevorgang, in dem der Zug erkannt wurde.
2. **Daten setzen:** `PORTA` mit neuem Sendesymbol schreiben, `CLK_own` dabei **unverändert** lassen.
3. Optional `T_SETUP_US` warten (Standard 0, siehe 3.4).
4. **Takt umschalten:** `PORTA` mit gleichem Symbol und `CLK_own = !CLK_own` schreiben.
   Dieser Pegelwechsel übergibt den Zug an die Gegenseite.

Damit ist jeder Zug genau **ein empfangenes und ein gesendetes Symbol**, und zwar in beiden Richtungen.
Ist nichts zu senden, sendet Layer 1 das Füllzeichen (Abschnitt 5.4). Die Leitung läuft also immer, solange beide Programme laufen.

### 3.3 Warum der Sender den Empfänger nicht überholen kann

Seite A schaltet ihren Takt nur, wenn sie am Zug ist. Danach ist B am Zug, und A kann erst wieder umschalten,
nachdem B **ihren** Takt umgeschaltet hat. B schaltet ihn aber erst, *nachdem* sie den neuen Takt von A gelesen
und dabei das Symbol übernommen hat. Zwischen zwei Taktwechseln einer Seite liegt also immer mindestens ein
Lesevorgang der Gegenseite, der den Zwischenzustand gesehen hat. Ein doppelter Wechsel zwischen zwei Lesevorgängen
ist damit **ausgeschlossen**, unabhängig davon, wie lange ein Zugriff dauert. Dasselbe gilt für die Daten:
Sie werden erst geändert, wenn die Gegenseite sie nachweislich gelesen hat.

### 3.4 Abtastung und Datenstabilität

- Der Empfänger übernimmt Daten **nur** bei einem Zug. Ändern sich die Daten, während der Takt noch steht
  (Schritt 2 der Gegenseite), wird das ignoriert, weil sich der Zug-Zustand nur über die Taktleitung ändert.
- Wenn der Takt umschaltet, liegen die neuen Daten schon seit mindestens einem kompletten USB-Zugriff an
  (Schritt 2 → 4), also für ≫ 100 µs. Elektrisch braucht das Einschwingen auf dem kurzen Kabel nur Nanosekunden.
  Deshalb ist `T_SETUP_US = 0` ausreichend. Die Konstante ist nur Reserve.
- Liest der Empfänger genau während der Taktflanke, sieht er entweder noch den alten Takt (dann kein Zug,
  er liest später wieder) oder schon den neuen Takt mit sicher stabilen Daten. Ein „halbes Symbol“ gibt es nicht.
- Optionale Entprellung `RX_CONFIRM_READS` (Standard 1): Steht der Wert auf 2, gilt ein Zug erst, wenn zwei
  aufeinanderfolgende Lesevorgänge denselben Takt und dieselben Daten liefern. Das kostet einen zusätzlichen
  Zugriff pro Symbol und ist nur für stark gestörte Aufbauten gedacht.

### 3.5 Schleife (Ablauf, kein Code)

Pro Schleifendurchlauf:
1. `PINA` lesen.
2. Wenn die Seite am Zug ist: Zug ausführen (3.2), Zeichenaufbau (Abschnitt 4), dann Layer 2 bedienen.
3. Wenn die Seite nicht am Zug ist: Layer 2 bedienen (STDIN/STDOUT nicht blockierend), dann `T_POLL_US` warten.

`T_SYMBOL_MIN_US` (Standard 0) legt einen Mindestabstand zwischen zwei eigenen Taktwechseln fest.
Das ist eine reine Bremse, etwa für Zeitlupe am Logic Analyser, und für die Korrektheit nicht nötig.

### 3.6 Start, Stillstand und Selbststabilisierung

- Beide Seiten starten mit `CLK_own = 0`.
- Läuft B noch nicht, liest A über den Pull-up `CLK_rx = 1`. Dann gilt 0 ≠ 1, A ist nicht am Zug und wartet.
  Es werden keine Müllsymbole erzeugt.
- Startet B, ist von da an bei jedem Zustand genau eine Seite am Zug, und der Ablauf beginnt von selbst.
  Ein erster „Zug“, der noch Pull-up- oder Startwerte enthält, liefert höchstens ein paar ungültige Symbole.
  Die verwirft die Zeichensynchronisation (Abschnitt 4).
- Eine Störung auf einer Taktleitung (Glitch) kann einen falschen Zug auslösen. Folge sind höchstens
  wenige verlorene oder doppelte Symbole. Die Zug-Regel gilt anschließend sofort wieder, weil sie nur vom
  aktuellen Pegelvergleich abhängt und keinen Zähler braucht. Den Rest übernehmen Zeichensynchronisation,
  CRC und ARQ.
- Bleibt der Takt stehen (Gegenseite beendet, Kabel ab), ruht die Leitung. Das erkennen die Watchdogs in Abschnitt 7.4.

---

## 4. Zeichenformat (9 Bit = 3 Symbole à 3 Bit)

### 4.1 Aufbau

Ein Zeichen besteht aus dem Sync-Bit F und dem Datenbyte b = d7…d0:

```
W = (F << 8) | b          9-Bit-Wort, MSB zuerst übertragen

Symbol 0 = W[8..6] = F  d7 d6
Symbol 1 = W[5..3] = d5 d4 d3
Symbol 2 = W[2..0] = d2 d1 d0

Symbol k (k = 0,1,2) = (W >> (6 - 3k)) & 0x7
Symbolbit 2 → Leitung D2, Symbolbit 1 → D1, Symbolbit 0 → D0
```

Begründung: MSB zuerst, und das Sync-Bit steht vorne am Zeichenanfang, wie in der Aufgabe gefordert.
Die Formel ist für Senden und Empfangen gleich.

### 4.2 Sync-Bit F

- Der Sender beginnt mit F = 0 und **wechselt F bei jedem gesendeten Zeichen**, Füllzeichen eingeschlossen:
  0, 1, 0, 1, …
- Das Sync-Bit gehört nicht zu den Nutzdaten.

### 4.3 Zeichenanfang erkennen (Einrasten)

Der Empfänger nummeriert die empfangenen Symbole fortlaufend: s_i, i = 0,1,2,…
Es gibt 3 mögliche Phasen p = i mod 3. Mit f_i = Bit 2 von s_i:

- Für jedes Symbol i ≥ 3: ist `f_i != f_(i-3)`, dann `c[i mod 3] += 1`, sonst `c[i mod 3] = 0`.
- **Eingerastet** auf Phase L, sobald `c[L] >= N_LOCK` (Standard 8). Kommen mehrere Phasen in Frage,
  gewinnt die mit dem größten Zähler.
- Im eingerasteten Zustand ist jedes Symbol mit `i mod 3 == L` ein Zeichenanfang. Nach 3 Symbolen wird
  das Byte aus `s_i[1..0], s_(i+1), s_(i+2)` zusammengesetzt und nach oben gegeben, sofern `c[L] >= N_LOCK`
  nach der Prüfung seines Sync-Bits gilt.
- Die Zähler laufen immer weiter, auch im eingerasteten Zustand.

Begründung: In der richtigen Phase wechselt F immer. In einer falschen Phase steht an dieser Stelle ein
Datenbit (d5 oder d2), und dass es 8-mal in Folge zufällig wechselt, hat die Wahrscheinlichkeit 2⁻⁸.

### 4.4 Resynchronisation nach Störung

- Bricht in der eingerasteten Phase L das Wechselmuster ab (`c[L]` wird 0), gilt die Synchronisation als
  **verloren**. Layer 1 meldet `SYNC_LOST` nach oben, und Layer 2 verwirft den angefangenen Rahmen.
  Danach wird wie in 4.3 neu eingerastet, typischerweise nach 8–10 Zeichen.
- Ein Symbolschlupf (verlorenes oder doppeltes Symbol) verschiebt die echte Phase. In der alten Phase L steht
  dann ein Datenbit, und das Muster bricht im Mittel nach ~2 Zeichen ab.
- Ein gekipptes F-Bit allein führt ebenfalls zu `SYNC_LOST`. Den betroffenen Rahmen holt ARQ zurück.
  Stabil vor schnell: lieber einmal unnötig neu synchronisieren als falsch zusammengesetzte Zeichen weitergeben.
- **Kein falsches Einrasten im Leerlauf:** Das Füllzeichen 0x7E = `0111 1110` hat d5 = 1 und d2 = 1.
  In beiden falschen Phasen ist das geprüfte Bit also konstant 1 und wechselt nie. Im Leerlauf kann
  der Empfänger nur auf die richtige Phase einrasten.

---

## 5. Block- und Rahmenformat (Layer 2)

### 5.1 Rahmen (vor dem Byte-Stuffing)

```
FLAG | TYPE | SEQ | ACKNO | LEN | PAYLOAD (LEN Byte) | CRC_HI | CRC_LO | FLAG
0x7E   1 B    1 B   1 B     1 B   0..64 B               2 B (big endian)  0x7E
```

| Feld | Bedeutung |
|---|---|
| FLAG | Rahmenbegrenzer 0x7E (Kennung/Start und Ende). Zwischen zwei Rahmen genügt ein Flag. |
| TYPE | Bits 0–3: Rahmentyp (siehe unten). Bit 7: **DONE** (Abschnitt 7). Bits 4–6: reserviert = 0. |
| SEQ | Sequenznummer 0–255 (mod 256). Gültig bei DATA und EOF, bei ACK/NAK = 0 und wird ignoriert. |
| ACKNO | Kumulatives ACK: nächste **erwartete** SEQ der Gegenrichtung. Gültig in **jedem** Rahmen (huckepack). |
| LEN | Länge der Nutzdaten: DATA 1–64, EOF/ACK/NAK 0. |
| PAYLOAD | Nutzdaten, beliebige Binärdaten. |
| CRC | CRC-16 über TYPE … letztes PAYLOAD-Byte (ungestopft), höherwertiges Byte zuerst. |

| Typ | Wert | Bedeutung |
|---|---|---|
| DATA | 0x1 | Nutzdatenblock |
| EOF | 0x2 | Ende des Datenstroms dieser Richtung (LEN = 0, eigene SEQ) |
| ACK | 0x3 | reine Bestätigung (Inhalt steckt in ACKNO) |
| NAK | 0x4 | „Rahmen kaputt angekommen, sende SEQ = ACKNO sofort neu“ |

Rahmen mit unbekanntem Typ, reservierten Bits ≠ 0, falscher Länge (Anzahl ungestopfter Bytes ≠ 4 + LEN + 2)
oder LEN > 64 werden verworfen und wie CRC-Fehler behandelt.

Begründung für das ACKNO-Feld in jedem Rahmen: Es kostet nur 1 Byte und sorgt dafür, dass eine Bestätigung auch
dann ankommt, wenn ein ACK-Rahmen verloren geht. Es ist kumulativ, also wird es durch spätere Rahmen nie falsch.

### 5.2 Byte-Stuffing

- Gestopft werden alle Bytes zwischen den Flags, also Kopf, Nutzdaten und CRC.
- `0x7E` → `0x7D 0x5E`, `0x7D` → `0x7D 0x5D` (Regel: `0x7D`, dann Byte XOR 0x20).
- Empfänger: Jedes `0x7E` beendet den bisherigen Puffer. Ist der Puffer nicht leer, wird er als Rahmen ausgewertet,
  danach beginnt ein neuer Puffer. Folgt auf `0x7D` ein `0x7E` oder kommt `SYNC_LOST`, wird der Puffer verworfen.
  Ein Puffer mit mehr als 4 + 255 + 2 Byte wird verworfen, und der Empfänger wartet auf das nächste Flag.
- Begründung: Der Rahmen ist eindeutig begrenzt, und nach jedem Fehler wird spätestens am nächsten Flag
  wieder aufgesetzt. Der Mehraufwand liegt für Zufallsdaten bei ~0,8 % und im ungünstigsten Fall bei 100 %.

**Größen:** ungestopft höchstens 70 Byte, gestopft höchstens 140 Byte + 2 Flags = **`MAX_FRAME_CHARS = 142` Zeichen**.
Ein ACK/NAK/EOF-Rahmen ist höchstens 2 · 6 + 2 = 14 Zeichen lang.

### 5.3 Prüfsumme: CRC-16/IBM-3740 („CRC-16/CCITT-FALSE“)

| Parameter | Wert |
|---|---|
| Polynom | 0x1021 (x¹⁶ + x¹² + x⁵ + 1) |
| Init | 0xFFFF |
| RefIn / RefOut | nein / nein (MSB zuerst) |
| XorOut | 0x0000 |
| Prüfwert „123456789“ | **0x29B1** |
| Restwert | CRC über Daten **plus** angehängte CRC (big endian) = **0x0000** |

Begründung:
- 0x1021 enthält den Faktor (x+1), dadurch werden alle ungeraden Bitfehlerzahlen erkannt. Bündelfehler bis
  16 Bit werden vollständig erkannt, ein verfälschtes Symbol ist höchstens ein 3-Bit-Bündel. Bis 32751 Datenbits
  ist die Hammingdistanz 4, unsere Rahmen haben höchstens 560 Bit.
- Init 0xFFFF erkennt auch führende Nullbytes, die bei Init 0 unsichtbar wären.
- Ohne Reflexion läuft die Berechnung MSB-zuerst wie die Bitübertragung und ist leicht von Hand nachzuvollziehen.
  Die Prüfung beim Empfang ist einfach „Rest = 0“.
- CRC-32 bräuchte 2 Byte mehr pro Rahmen (~3 %) und bringt bei 70-Byte-Rahmen keinen nennenswerten Gewinn.
  Bleibt ein zufälliger Mehrbitfehler unerkannt, liegt das bei 2⁻¹⁶ pro fehlerhaftem Rahmen.

Prüfbeispiel: DATA, SEQ 0, ACKNO 0, LEN 1, Nutzlast `'A'` → `01 00 00 01 41`, CRC = **0xD089**.
Auf der Leitung (kein Stuffing nötig): `7E 01 00 00 01 41 D0 89 7E`.
Weitere Werte zum Testen: ACK mit ACKNO 1 (`03 00 01 00`) → CRC 0x2C2D, EOF mit SEQ 1 (`02 01 00 00`) → CRC 0x5E98.

### 5.4 Leerlauf / Füllzeichen

- Hat Layer 1 an einer Zeichengrenze nichts in der Sende-Queue, sendet es das Füllzeichen **0x7E**.
  Für Layer 2 sind das nur zusätzliche Flags, die ignoriert werden.
- **Pflicht für Layer 2:** Ein Rahmen wird immer **vollständig auf einmal** in die Sende-Queue gelegt.
  Sonst könnte ein Füllzeichen mitten in den Rahmen geraten und ihn als Flag teilen.

### 5.5 Maximale Blockgröße: Begründung für 64 Byte

- Bei geschätzt ~45 Zeichen/s (Abschnitt 9) dauert ein voller Rahmen ~3 s. Eine Wiederholung kostet also
  wenig, und bei Fehlerinjektion bleibt der Durchsatz brauchbar.
- Overhead pro Block: 7 Byte (4 Kopf + 2 CRC + 1 Flag) auf 64 Byte, also ~10 %.
- LEN passt in 1 Byte. Die Konstante darf bis 255 erhöht werden, dann müssen `MAX_FRAME_CHARS` und die Timeouts
  neu berechnet werden.
- Die Puffer sind klein und fest. Der Speicherbedarf hängt nicht von der Dateigröße ab.

---

## 6. ARQ im Full-Duplex

### 6.1 Prinzip

Die beiden Richtungen sind **zwei unabhängige Stop-and-Wait-Verbindungen**, die sich das Medium teilen.
Jede Seite ist gleichzeitig Sender (Richtung „eigene Daten“) und Empfänger (Richtung „fremde Daten“).

Begründung für Stop-and-Wait statt Fenster: Es gibt höchstens einen offenen Block pro Richtung, keine
Pufferverwaltung für mehrere Blöcke und keine Fensterarithmetik. Duplikate erkennt man durch einen einzigen
Vergleich. Ein Fenster (Go-Back-N mit 2–4 Blöcken) würde die Wartezeit auf das ACK überbrücken, ungefähr
Faktor 1,5–2 im Durchsatz. Laut Vorgabe gilt aber stabil vor schnell. Spätere Erweiterung siehe Abschnitt 10.

### 6.2 Zustände

| Sender (eigene Richtung) | Empfänger (fremde Richtung) |
|---|---|
| `tx_seq`: SEQ des nächsten bzw. offenen Blocks, Start 0 | `rx_expected`: nächste erwartete SEQ, Start 0 |
| `outstanding`: ein unbestätigter Rahmen (Kopie, ≤ 64 Byte) oder keiner | `ack_owed`, `nak_owed`: Flags |
| `retries`, `timer_start` (in Zeichen) | `rx_done`: EOF empfangen |
| `tx_done`: eigenes EOF bestätigt | |

### 6.3 Senderregeln

1. Ist kein Block offen und liegen STDIN-Daten vor, wird ein DATA-Rahmen aus **bis zu** 64 sofort verfügbaren
   Bytes gebaut. Es wird nicht gewartet, bis ein Block voll ist, damit Textzeilen ohne Verzögerung durchgehen.
   SEQ = `tx_seq`.
2. Meldet STDIN EOF und ist kein Block offen, wird ein EOF-Rahmen mit SEQ = `tx_seq` gesendet. Bei **leerer Eingabe**
   ist das sofort der erste Rahmen mit SEQ 0.
3. Ein ACKNO (aus *irgendeinem* gültigen Rahmen) mit `ACKNO == outstanding.SEQ + 1 (mod 256)` bestätigt den offenen
   Block: Kopie verwerfen, `tx_seq += 1`, `retries = 0`. War es der EOF-Rahmen, gilt `tx_done = true`.
   Jeder andere ACKNO-Wert ändert nichts.
4. **NAK** mit `ACKNO == outstanding.SEQ`: Block sofort neu senden. Ein NAK mit `ACKNO == outstanding.SEQ + 1`
   gilt wie ein ACK (Regel 3), denn er bestätigt den Vorgänger implizit.
5. **Timeout:** Sind seit dem Übergeben des Rahmens an Layer 1 `T_ACK_CHARS` Zeichen gesendet worden, ohne dass
   ein ACK kam, wird neu gesendet.
6. Jede Wiederholung (NAK oder Timeout) zählt `retries += 1`, startet den Timer neu und erzeugt eine Meldung auf STDERR.
7. Bei `retries > MAX_RETRIES` (Standard 20): Fehlermeldung, Port freigeben, Exit-Code 3.
   Begründung: Gehen bei 50 % Rahmenverlust 20 Wiederholungen in Folge schief, liegt das bei 2⁻²⁰ ≈ 10⁻⁶.
   Wird der Wert erreicht, ist die Leitung praktisch unbrauchbar, und eine klare Fehlermeldung ist besser als endloses Hängen.

### 6.4 Empfängerregeln

| Empfangen | Aktion |
|---|---|
| gültiger DATA/EOF mit `SEQ == rx_expected` | Nutzdaten sofort auf STDOUT (bei EOF: `rx_done = true`, STDOUT leeren), `rx_expected += 1`, `ack_owed = true` |
| gültiger DATA/EOF mit `SEQ == rx_expected − 1` | **Duplikat** (ACK ging verloren): verwerfen, Meldung auf STDERR, `ack_owed = true` |
| gültiger DATA/EOF mit anderer SEQ | Protokollfehler: verwerfen, Meldung auf STDERR, `ack_owed = true` |
| DATA nach `rx_done` | Protokollfehler: verwerfen, Meldung auf STDERR |
| gültiger ACK/NAK | nur Senderregeln 3/4 anwenden, **nie** beantworten (keine ACK-Schleifen) |
| CRC- oder Formatfehler, Puffer zwischen zwei Flags ≥ 6 Byte | verwerfen, Meldung auf STDERR, `nak_owed = true` |
| kürzerer Puffer, `SYNC_LOST`, Abbruch per `7D 7E` | verwerfen, Meldung auf STDERR (kein NAK, weil kein Rahmen erkennbar ist) |

Duplikate erkennt man an genau einem Vergleich: Bei Stop-and-Wait kann der Sender nur `rx_expected` (neu) oder
`rx_expected − 1` (Wiederholung) schicken. Die 8-Bit-SEQ ist mehr als nötig (1 Bit würde reichen). Sie wurde
gewählt, weil man sie in Logs und am Analyser eindeutig zuordnen kann und unerwartete Werte als Protokollfehler auffallen.

### 6.5 Was als Nächstes gesendet wird (Vorrang)

Layer 2 legt nur dann einen neuen Rahmen in die Sende-Queue, wenn sie **leer** ist, also an einer Rahmengrenze.
Gesendet wird dann das Erste, was zutrifft:

1. `nak_owed` → NAK-Rahmen (ACKNO = `rx_expected`), beide Flags löschen
2. `ack_owed` → ACK-Rahmen (ACKNO = `rx_expected`), Flag löschen
3. fällige Wiederholung des offenen Blocks
4. neuer DATA/EOF-Rahmen (Regeln 6.3.1/6.3.2)
5. im DONE-Zustand: alle `T_DONE_REPEAT_CHARS` Zeichen ein ACK-Rahmen mit DONE-Bit (Abschnitt 7)
6. sonst nichts, und Layer 1 sendet Füllzeichen

Begründung: Ein eigener ACK-Rahmen ist höchstens 14 Zeichen lang und geht vor dem nächsten Datenblock raus.
Die Gegenseite wartet dadurch höchstens den Rest des laufenden Rahmens plus 14 Zeichen auf ihre Bestätigung.
Mit reinem Huckepack wären es bis zu 2 volle Rahmen, weil das ACKNO erst nach der CRC am Rahmenende gilt.
Pro empfangenem Rahmen entsteht höchstens ein ACK/NAK, die eigenen Daten können also nicht ausgehungert werden.
Jeder Rahmen trägt zusätzlich das aktuelle ACKNO.

### 6.6 Timeout-Bemessung

Gezählt wird in gesendeten Zeichen (Füllzeichen eingeschlossen), Startpunkt ist die Übergabe des Rahmens an Layer 1.
Ungünstigster Fall bis zum ACK: eigener Rahmen (142) + laufender Rahmen der Gegenseite (142) + deren ACK (14) + Reserve.

`T_ACK_CHARS = 450` (≈ 3 · `MAX_FRAME_CHARS`). Bei ~45 Zeichen/s sind das ~10 s. Der Normalfall eines kaputten
Rahmens läuft aber über NAK und ist schneller. Das Timeout greift nur, wenn ein Rahmen ganz verschwindet
(z. B. Flag zerstört) oder ein ACK/NAK verloren geht.

Begründung für Zeichen statt Zeit: Wegen des Ping-Pong-Verfahrens (3.2) sendet jede Seite genau ein Symbol pro
empfangenem Symbol. Beide Seiten zählen also im selben Takt. Ein so bemessenes Timeout ist nie zu kurz, auch wenn
USB oder der andere PC zeitweise langsam sind. Steht die Leitung ganz still, zählt das Timeout nicht weiter.
Dafür gibt es die Watchdogs (7.4).

---

## 7. Dateiende und sauberes Beenden

### 7.1 Begriffe

- `tx_done`: eigener EOF-Rahmen wurde bestätigt, die Gegenseite hat also alle meine Daten.
- `rx_done`: EOF der Gegenseite wurde empfangen, ich habe also alle ihre Daten.
- **DONE** = `tx_done && rx_done`. Ab dann wird in **jedem** gesendeten Rahmen das DONE-Bit (TYPE Bit 7) gesetzt.

### 7.2 Ablauf

1. Jede Richtung endet mit ihrem eigenen EOF-Rahmen. Der wird bestätigt und wiederholt wie DATA.
   Das funktioniert auch, wenn eine Seite nichts sendet (leere Eingabe, dann ist EOF mit SEQ 0 der erste Rahmen).
2. Im DONE-Zustand beantwortet die Seite weiterhin wiederholte EOF-Rahmen der Gegenseite mit ACK. Das ist nötig,
   falls das letzte ACK verloren ging. Außerdem schickt sie periodisch ACK-Rahmen mit DONE-Bit (6.5, Punkt 5).
3. **Beenden mit Exit-Code 0**, sobald eine der folgenden Bedingungen erfüllt ist:
   - a) DONE **und** ein gültiger Rahmen mit DONE-Bit von der Gegenseite empfangen **und** danach mindestens ein
     eigener Rahmen mit DONE-Bit vollständig gesendet **und** danach noch `N_TAIL_FILL = 2` Füllzeichen gesendet.
   - b) DONE **und** die Leitung steht seit `T_DONE_STALL_MS = 1000` ms still (Gegenseite hat schon beendet).
   - c) DONE **und** seit Erreichen von DONE `T_LINGER_CHARS = 450` Zeichen gesendet, ohne dass ein wiederholtes
     EOF kam. Ein wiederholtes EOF setzt diesen Zähler zurück.
4. Vor dem Beenden: STDOUT leeren, Port freigeben (2.3).

Begründung:
- DONE heißt aus Sicht einer Seite schon „alles ist angekommen, in beide Richtungen“. Danach ist jedes Beenden
  korrekt. Die Regeln a–c entscheiden nur, *wann*.
- a) ist der schnelle Normalfall. Die 2 Füllzeichen danach stellen sicher, dass die Gegenseite das abschließende
  Flag gelesen hat: Wegen des Ping-Pong-Verfahrens hat sie jedes meiner Symbole gelesen, bevor ich das nächste
  sende. Erst danach werden die Pins hochohmig.
- b) deckt ab, dass die Gegenseite nach a) zuerst beendet. Ohne Ping-Pong-Partner steht die Leitung, und
  nach 1 s ist klar, dass sie fertig ist.
- c) entspricht TIME_WAIT bei TCP. Ging mein letztes ACK verloren, wiederholt die Gegenseite ihr EOF innerhalb von
  `T_ACK_CHARS`, und ich bin dann noch da, um es zu bestätigen.

### 7.3 Ctrl+C

SIGINT/SIGTERM: Schleife verlassen, Port freigeben (2.3), Meldung auf STDERR, Exit-Code 130.
Die Gegenseite merkt das über ihren Watchdog (7.4).

### 7.4 Watchdogs (Wanduhr)

| Fall | Bedingung | Verhalten |
|---|---|---|
| Gegenseite noch nie gesehen (vor dem ersten gültigen Rahmen) | Leitung steht | unbegrenzt warten, alle 5 s „warte auf Gegenseite“ auf STDERR |
| Verbindung bestand, nicht DONE | kein Zug seit `T_LINK_DEAD_MS = 30000` ms | Fehlermeldung, Port freigeben, Exit-Code 4 |
| DONE | kein Zug seit `T_DONE_STALL_MS` | normales Ende, Exit-Code 0 (7.2 b) |

Hinweis: Blockiert STDOUT (z. B. ein langsamer Leser an der Pipe), steht auch der Ping-Pong-Takt.
Das ist für die Daten unschädlich, kann aber nach 30 s den Watchdog der Gegenseite auslösen.

### 7.5 Exit-Codes

| Code | Bedeutung |
|---|---|
| 0 | Erfolgreich, beide Richtungen vollständig |
| 1 | Aufruffehler (Seite fehlt oder ist falsch) |
| 2 | B15 nicht erreichbar oder Initialisierung fehlgeschlagen, Plausibilitätsprüfung (2.3) fehlgeschlagen |
| 3 | `MAX_RETRIES` überschritten |
| 4 | Verbindung verloren (`T_LINK_DEAD_MS`) |
| 130 | Abbruch durch Ctrl+C / Signal |

### 7.6 Meldungen auf STDERR (Mindestumfang)

Alle Meldungen beginnen mit `[A]` bzw. `[B]`. Folgende Ereignisse müssen gemeldet werden. Der Wortlaut ist frei,
er muss aber eindeutig sein, denn die Meldungen werden bei der Abnahme mit Fehlerinjektion geprüft:

- Start: Seite, DDRA-Wert, Konstanten
- `SYNC_LOST` und Wieder-Einrasten
- CRC- oder Formatfehler (verworfen, NAK gesendet)
- Duplikat verworfen (mit SEQ), Protokollfehler
- **jede Wiederholung**: SEQ, Nummer der Wiederholung, Grund (NAK/Timeout)
- EOF gesendet/empfangen, DONE, Beenden mit Grund (a/b/c) und Statistik

---

## 8. Konstanten (alle zentral einstellbar)

| Konstante | Standard | Schicht | Bedeutung |
|---|---|---|---|
| `T_POLL_US` | 200 | L1 | Pause nach einem Lesevorgang ohne Zug (gegen Burst-Zugriffe) |
| `T_SETUP_US` | 0 | L1 | Pause zwischen „Daten setzen“ und „Takt umschalten“ |
| `T_SYMBOL_MIN_US` | 0 | L1 | Mindestabstand zwischen eigenen Taktwechseln (Zeitlupe für den Analyser) |
| `RX_CONFIRM_READS` | 1 | L1 | Anzahl übereinstimmender Lesevorgänge für einen Zug (Entprellung) |
| `N_LOCK` | 8 | L1 | Sync-Wechsel in Folge bis zum Einrasten |
| `FILL_CHAR` | 0x7E | L1 | Füllzeichen |
| `MAX_PAYLOAD` | 64 | L2 | Nutzdaten pro Block |
| `MAX_FRAME_CHARS` | 142 | L2 | abgeleitet: 2 · (4 + MAX_PAYLOAD + 2) + 2 |
| `T_ACK_CHARS` | 450 | L2 | ACK-Timeout in gesendeten Zeichen |
| `MAX_RETRIES` | 20 | L2 | Wiederholungen pro Block bis zum Abbruch |
| `T_DONE_REPEAT_CHARS` | 30 | L2 | Abstand der DONE-ACKs im DONE-Zustand |
| `T_LINGER_CHARS` | 450 | L2 | Nachlauf nach DONE (7.2 c) |
| `N_TAIL_FILL` | 2 | L2 | Füllzeichen nach dem letzten Rahmen vor dem Beenden |
| `T_DONE_STALL_MS` | 1000 | L2 | Stillstand im DONE-Zustand bis zum Ende |
| `T_LINK_DEAD_MS` | 30000 | L2 | Stillstand bis zum Abbruch |

---

## 9. Durchgerechnetes Beispiel: `'A'` = 0x41 auf Seite A

### 9.1 Byte → 9 Bit → 3 Symbole

Angenommen, das Zeichen wird mit Sync-Bit **F = 1** gesendet (das vorige Zeichen hatte F = 0).

```
b = 0x41 = 0100 0001
W = F<<8 | b = 1 0100 0001  (0x141)

Symbol 0 = W[8..6] = 1 0 1   = 5   (F, d7, d6)
Symbol 1 = W[5..3] = 0 0 0   = 0   (d5, d4, d3)
Symbol 2 = W[2..0] = 0 0 1   = 1   (d2, d1, d0)
```

(Mit F = 0 wäre Symbol 0 = `001` = 1, die Symbole 1 und 2 blieben gleich.)

### 9.2 Pegel an PortA, Seite A

Ausgangszustand: CLK_A = 0. `PORTA = 0xF0 | (CLK<<3) | sym`. PA4–PA7 sind Eingänge und werden als 1 geschrieben
(Pull-up). Ihren tatsächlichen Pegel bestimmt Seite B.

| Schritt | Aktion | PA7–PA4 (geschrieben) | PA3 CLK_A | PA2 D2 | PA1 D1 | PA0 D0 | `PORTA` |
|---|---|---|---|---|---|---|---|
| 0 | Ruhe (vorheriger Zustand) | 1111 | 0 | · | · | · | – |
| 1a | Daten Symbol 0 = 101 | 1111 | 0 | 1 | 0 | 1 | `0xF5` |
| 1b | **Takt 0→1**: Zug geht an B | 1111 | **1** | 1 | 0 | 1 | `0xFD` |
| – | warten, bis B den Takt umschaltet (CLK_B wird 1, also CLK_A = CLK_B) | | | | | | |
| 2a | Daten Symbol 1 = 000 | 1111 | 1 | 0 | 0 | 0 | `0xF8` |
| 2b | **Takt 1→0** | 1111 | **0** | 0 | 0 | 0 | `0xF0` |
| – | warten auf CLK_B = 0 | | | | | | |
| 3a | Daten Symbol 2 = 001 | 1111 | 0 | 0 | 0 | 1 | `0xF1` |
| 3b | **Takt 0→1** | 1111 | **1** | 0 | 0 | 1 | `0xF9` |

Seite B tastet bei 1b, 2b und 3b ab, und zwar bei dem Lesevorgang, in dem sie den neuen Pegel von PA3 sieht.
Sie liest dabei die Symbole 5, 0, 1 von PA2–PA0 und setzt `1 0100 0001` zusammen: F = 1 passt zum Wechselmuster,
das Byte ist 0x41. Zwischen den Schritten gibt B im selben Ping-Pong ihr eigenes Symbol auf PA4–PA6/PA7 aus.

Für Seite B wäre das Muster gleich, nur im oberen Nibble: `PORTA = 0x0F | (CLK<<7) | (sym<<4)`,
also `0x5F, 0xDF, 0x8F, 0x0F, 0x1F, 0x9F`.

### 9.3 Einbettung in einen Rahmen

`'A'` als einziger Inhalt des ersten Blocks: `7E 01 00 00 01 41 D0 89 7E` (CRC siehe 5.3).
Das sind 9 Zeichen, also 27 Symbole bzw. 27 Züge pro Richtung.

---

## 10. Durchsatzabschätzung (unter Annahme ~1 ms pro B15-Zugriff)

Pro Symbolpaar (je ein Symbol in beide Richtungen) braucht jede Seite 1 Lesezugriff mit Treffer, 2 Schreibzugriffe
und im Mittel ~0,5–1 Lesezugriff ohne Treffer, zusammen ≈ 2 · 3,5 ms ≈ 7 ms.
Das ergibt ~140 Symbole/s ≈ **~45 Zeichen/s pro Richtung**. Nach Abzug von Overhead und ACK-Wartezeit
(Stop-and-Wait, η ≈ 0,5–0,6) bleiben **~25 Byte/s Nutzdaten pro Richtung**. Das muss gemessen werden (Abschnitt 11).

Mögliche Beschleunigungen nach stabiler Grundversion (jeweils mit Begründung und Freigabe):
Fenster mit 2–4 Blöcken (Go-Back-N) gegen die ACK-Wartezeit, größere `MAX_PAYLOAD`,
`T_POLL_US = 0`, Daten und Takt in einem Schreibzugriff (erkauft mit seltenen, aber möglichen Fehlabtastungen an der Flanke).

---

## 11. Offene Punkte / Schnittstelle Layer 1 ↔ Layer 2

### 11.1 Offene Punkte (vor bzw. bei der Implementierung zu klären)

1. **Dauer eines B15-Zugriffs** messen (`setRegister`/`getRegister` je 1000×). Davon hängen die Durchsatzangabe
   und `T_POLL_US` ab. An der Korrektheit ändert sich nichts.
2. Kehrt `setRegister` erst zurück, wenn das Board den Wert gesetzt hat (synchron)? Angenommen ist ja.
   Falls nein, bleibt die Reihenfolge Daten → Takt trotzdem erhalten, weil das Board die Befehle der Reihe nach
   ausführt. `T_SETUP_US` ist die Reserve.
3. **Pull-ups an PortA:** Ist auf dem B15 an PortA keine Beschaltung, die gegen interne Pull-ups arbeitet?
   Falls doch, die Eingangsbits als 0 schreiben. Dann muss man beim Start mit zufälligen Taktwechseln rechnen,
   die von der Zeichensynchronisation abgefangen werden.
4. **Kabel wirklich 1:1?** Vor dem ersten Test mit dem Analyser prüfen. Bei einem gekreuzten Kabel müssen beide Seiten
   denselben Nibble verwenden, also eine andere Belegung als hier.
5. Lässt sich `getRegister(&PINA)` auf dem B15 direkt so lesen (Symbolname, Wirkung)? Gemäß der B15-API in der
   Rollenbeschreibung angenommen.
6. Für die Abnahme festlegen, an welchen Analyser-Kanälen welche Pins liegen. Empfehlung: Kanal n = PAn.

### 11.2 Schnittstelle Layer 1 ↔ Layer 2 – **verbindlich, umgesetzt in `src/phy/port.hpp`, `src/phy/phy.hpp`, `src/link/link.hpp`**

Abweichung zum ursprünglichen Vorschlag: TX-Queue 1024 statt 512 Byte, damit auch bei
`max_payload = 255` (Rahmen bis 524 Zeichen) ein ganzer Rahmen hineinpasst.

**Hardware-Abstraktion (unterhalb von Layer 1):** drei Funktionen mit zwei Implementierungen (B15 und Simulation):
`setDirection(ddr)`, `writePort(wert8)`, `readPort() → wert8`, dazu `release()`.
Die Simulation bildet das 1:1-Kabel nach: Ein gemeinsames Byte pro Seite, `readPort` setzt aus dem eigenen
Ausgang und dem Ausgang der Gegenseite zusammen (bei nicht getriebenen Eingängen Pull-up = 1). Die Fehlerinjektion
sitzt genau hier: Datenbits kippen, Taktglitches einstreuen, Symbole verschlucken.

**Layer 1 bietet nach oben an:**

| Element | Beschreibung |
|---|---|
| `open(seite)` / `close()` | Init nach 2.3, inklusive Plausibilitätsprüfung; Freigabe des Ports |
| `step() → bool` | ein Schleifendurchlauf nach 3.5, liefert „Zug fand statt“. Nicht blockierend, abgesehen von der Dauer der B15-Zugriffe |
| TX-Queue | fester Ringpuffer, Kapazität 512 Byte. `txPush(bytes, n) → bool` legt alles oder nichts ab (ganze Rahmen, 5.4). `txEmpty()`; `txIdle()` = Queue leer und kein Zeichen mehr in Arbeit |
| RX-Queue | fester Ringpuffer mit 512 Einträgen zu 16 Bit: 0x000–0x0FF = Datenbyte, 0x100 = `SYNC_LOST`, 0x101 = `SYNC_OK`. `rxPop() → optional`. Läuft sie über, wird `SYNC_LOST` eingetragen und gezählt |
| Zähler | `txCharCount` (gesendete Zeichen inkl. Füllzeichen, monoton): Zeitbasis für alle `*_CHARS`-Timeouts. `msSinceLastTurn()`: für die Watchdogs. Statistik (Züge, Sync-Verluste) |

**Ablaufvorschlag:** ein einziger Thread. Hauptschleife: `phy.step()` → `link.step()`. `link.step()` holt alle
RX-Einträge ab, liest STDIN über `poll()` mit Timeout 0 nicht blockierend und legt bei leerer TX-Queue den nächsten
Rahmen nach 6.5 ab. Begründung: Es gibt nur einen Thread, also keine Synchronisation zwischen Threads, und die
B15-Regel „ein Thread“ ist automatisch erfüllt. Weil Layer 2 bei jedem Durchlauf abholt, kann die RX-Queue
praktisch nicht überlaufen. Die Queues sind trotzdem fest begrenzt, also ist auch der Speicher konstant.

Alternative: STDIN-Lesethread plus Queues mit Mutex. Erst dann sinnvoll, wenn `poll()` auf einer Plattform nicht genügt.

---

## 12. Getroffene Annahmen

- B15-Zugriff ~1 ms, schwankend, aber synchron (11.1, Punkte 1 und 2).
- PortA des B15 entspricht direkt PORTA/DDRA/PINA des AVR, interne Pull-ups sind nutzbar (11.1, Punkt 3).
- Das Patchkabel verbindet Pin n mit Pin n (11.1, Punkt 4), und eine gemeinsame Masse ist über den Aufbau gegeben.
- Beide Seiten nutzen dieselben Konstanten (dasselbe Programm).
- Störungen sind selten und kurz (Glitches, einzelne Bitfehler). Bei Dauerstörungen greift `MAX_RETRIES`.
