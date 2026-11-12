// phy.hpp – VERBINDLICHE Schnittstelle Layer 1 -> Layer 2 (PROTOCOL.md 11.2, festgelegt in Phase 2).
//
// Layer 1 überträgt einen Strom von 8-Bit-Zeichen in beide Richtungen gleichzeitig
// (Ping-Pong-Takt, 9-Bit-Zeichen, Sync-Bit, Füllzeichen). Rahmen kennt Layer 1 nicht.
// Alles läuft in EINEM Thread: main() ruft abwechselnd phy.step() und link.step().
// Nur Phy greift (über Port) auf das B15 zu.
//
// Eigentümer: b15-phy implementiert phy.cpp und darf den private-Teil frei gestalten.
// Der public-Teil ist die Vereinbarung mit link-arq und wird nur vom Lead geändert.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#include "../common/config.hpp"
#include "../common/ringbuf.hpp"
#include "port.hpp"

// Einträge der RX-Queue (16 Bit): 0x000..0x0FF = Datenbyte, sonst Ereignis.
enum : uint16_t {
    RX_SYNC_LOST = 0x100,   // Zeichensynchronisation verloren (4.4) -> Layer 2 verwirft Rahmen
    RX_SYNC_OK   = 0x101,   // (wieder) eingerastet (4.3)
};

struct PhyStats {
    uint64_t turns = 0;        // ausgeführte Züge (= gesendete = empfangene Symbole)
    uint64_t idleReads = 0;    // Lesevorgänge ohne Zug
    uint64_t txChars = 0;      // gesendete Zeichen inkl. Füllzeichen
    uint64_t txFill = 0;       // davon Füllzeichen
    uint64_t rxChars = 0;      // nach oben gegebene Zeichen
    uint64_t syncLost = 0;
    uint64_t rxOverflow = 0;
};

class Phy {
public:
    static constexpr std::size_t TX_CAPACITY = 1024;  // >= max_frame_chars bei max_payload 255 (524)
    static constexpr std::size_t RX_CAPACITY = 512;

    Phy(const Config& cfg, Port& port);
    ~Phy();                                  // ruft close()

    // Init nach PROTOCOL.md 2.3 inkl. Plausibilitätsprüfung. false + err bei Fehler.
    bool open(std::string& err);
    // Port freigeben (DDRA=0, PORTA=0). Idempotent, auch nach Fehlern aufrufbar.
    void close();

    // Ein Schleifendurchlauf nach 3.5: PINA lesen; wenn am Zug -> Zug ausführen und true;
    // sonst T_POLL_US warten und false. Blockiert nie länger als wenige Portzugriffe.
    bool step();

    // Legt n Bytes ALLE oder KEINE in die Sende-Queue (ganze Rahmen, 5.4).
    bool txPush(const uint8_t* data, std::size_t n);
    std::size_t txFree() const;
    bool txEmpty() const;    // Queue leer (aktuelles Zeichen evtl. noch in Arbeit)
    bool txIdle() const;     // Queue leer UND kein Nicht-Füllzeichen mehr in Arbeit

    // Nächsten RX-Eintrag holen (Datenbyte oder RX_SYNC_*). false, wenn leer.
    bool rxPop(uint16_t& entry);

    // Zeitbasis für alle *_CHARS-Timeouts: gesendete Zeichen inkl. Füllzeichen, monoton.
    uint64_t txCharCount() const;
    // Wanduhr seit dem letzten Zug (für Watchdogs 7.4).
    uint64_t msSinceLastTurn() const;

    const PhyStats& stats() const;

    // true, wenn ein Portzugriff fehlgeschlagen ist (Port wurde freigegeben, keine Zuege mehr).
    // main() beendet dann mit EXIT_HW, statt auf den 30-s-Watchdog zu warten.
    bool failed() const;

private:
    // ---- frei gestaltbar durch b15-phy ----
    const Config& cfg_;
    Port& port_;
    struct Impl;
    Impl* impl_ = nullptr;
};
