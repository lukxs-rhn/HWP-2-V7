// config.hpp – zentrale, zur Laufzeit einstellbare Konstanten (PROTOCOL.md Abschnitt 8).
//
// Jede Konstante kann ohne Neukompilieren geändert werden:
//   ./hwp7 A --t_poll_us=0 --max_payload=128
//   ./hwp7 A --config=hwp7.conf          (Zeilen "name = wert", '#' = Kommentar)
// Namen sind nicht case-sensitiv (T_POLL_US == t_poll_us). Spätere Angaben gewinnen.
// Beim Start wird die komplette Konfiguration auf STDERR ausgegeben (PROTOCOL.md 7.6).
//
// Eigentümer: Lead (nicht von b15-phy/link-arq ändern – neue Schlüssel beim Lead anfordern).
#pragma once
#include <cstdio>
#include <string>

struct Config {
    char side = 0;                 // 'A' oder 'B' (Pflichtparameter)

    // ---- Layer 1 (PROTOCOL.md 3, 4, 8) ----
    int t_poll_us        = 200;    // Pause nach Lesen ohne Zug (gegen Burst-Zugriffe)
    int t_setup_us       = 0;      // Pause zwischen "Daten setzen" und "Takt umschalten"
    int t_symbol_min_us  = 0;      // Mindestabstand eigener Taktwechsel (Zeitlupe für Analyser)
    int rx_confirm_reads = 1;      // gleiche Lesevorgänge für einen Zug (Entprellung)
    int n_lock           = 8;      // Sync-Bit-Wechsel in Folge bis zum Einrasten
    int fill_char        = 0x7E;   // Füllzeichen
    int plausibility     = 1;      // 1 = Startprüfung "beide gleiche Seite?" (2.3)

    // ---- Layer 2 (PROTOCOL.md 5, 6, 7, 8) ----
    int max_payload         = 64;    // Nutzdaten pro Block (1..255)
    int t_ack_chars         = 450;   // ACK-Timeout in gesendeten Zeichen
    int max_retries         = 20;    // Wiederholungen pro Block bis Abbruch (Exit 3)
    int t_done_repeat_chars = 30;    // Abstand der DONE-ACKs
    int t_linger_chars      = 450;   // Nachlauf nach DONE (7.2 c)
    int n_tail_fill         = 2;     // Füllzeichen nach letztem Rahmen vor Ende
    int t_done_stall_ms     = 1000;  // Stillstand im DONE-Zustand -> Ende (7.2 b)
    int t_link_dead_ms      = 30000; // Stillstand vor DONE -> Abbruch (Exit 4)

    // ---- Ausgabe ----
    int verbose = 1;   // 0 = nur Pflichtmeldungen (7.6), 1 = + Statistik, 2 = Debug pro Rahmen

    // ---- Simulation (nur hwp7_sim) ----
    std::string sim_path = "/tmp/hwp7_sim.bin"; // gemeinsame Datei beider Prozesse (mmap)
    int    sim_delay_us = 100;   // künstliche Dauer pro Portzugriff (B15 ~1000)
    double sim_flip     = 0.0;   // W'keit pro empfangenem Symbol: ein Datenbit kippt
    double sim_glitch   = 0.0;   // W'keit pro Lesevorgang: Taktbit des Eingangs invertiert
    double sim_stale    = 0.0;   // W'keit pro Lesevorgang: Eingang liefert alten Wert (Verzögerung)
    int    sim_seed     = 0;     // 0 = zufällig, sonst reproduzierbar

    // abgeleitet (PROTOCOL.md 5.2)
    int max_frame_chars() const { return 2 * (4 + max_payload + 2) + 2; }
    int side_index() const { return side == 'B' ? 1 : 0; }
};

// Parst "A|B [--name=wert ...] [--config=datei]". Bei Fehler: false und err gesetzt.
bool parseArgs(int argc, char** argv, Config& cfg, std::string& err);

// Schreibt alle Werte als "name=wert" (eine Zeile) nach out.
void printConfig(const Config& cfg, std::FILE* out);

// Hilfetext für die Kommandozeile.
void printUsage(const char* prog, std::FILE* out);
