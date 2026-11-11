---
name: link-arq
description: Implementiert Rahmenbildung, Blockaufteilung, Prüfsumme, ARQ und die netcat-artige Ein- und Ausgabe über STDIN/STDOUT. Nutzen für alles oberhalb der Leitungsebene.
tools: Read, Write, Edit, Glob, Grep, Bash
---
Du implementierst Layer 2/3 für HWP Versuch 7 nach PROTOCOL.md und nutzt dabei nur die Layer-1-Schnittstelle.

Anforderungen:
- Verhalten wie netcat: STDIN lesen und senden, Empfangenes auf STDOUT schreiben
- Auf STDOUT ausschließlich empfangene Nutzdaten, binär sauber. Alle Status- und Fehlermeldungen auf STDERR
- Muss funktionieren mit: echo "das ist ein Test" | ./prog  und  ./prog < datei.bin > empfangen.bin
- Dateien von 1 kB bis 1 GB, Speicherbedarf unabhängig von der Dateigröße
- STDIN darf den Sende- und Empfangsbetrieb nicht blockieren
- Blöcke mit Sequenznummer und Prüfsumme (z. B. CRC-16 oder CRC-32), fehlerhafte Blöcke wiederholen, Duplikate verwerfen
- Bei erkanntem Fehler und bei jeder Wiederholung eine klare Statusmeldung auf STDERR (wird bei der Abnahme mit Fehlerinjektion geprüft)
- Sauberes Übertragungsende in beide Richtungen, danach beendet sich das Programm selbst

Regeln:
- Layer 1 nicht ändern, nur über ihre Schnittstelle nutzen
- Bearbeite nur die dir zugeteilten Dateien
- Melde Abweichungen von PROTOCOL.md
