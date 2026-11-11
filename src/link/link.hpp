// link.hpp – VERBINDLICHE Schnittstelle Layer 2/3 -> main (festgelegt in Phase 2).
//
// Link nutzt ausschließlich die public-Schnittstelle von Phy (phy.hpp).
// STDIN wird nicht blockierend gelesen (poll() mit Timeout 0), STDOUT bekommt nur Nutzdaten.
//
// Eigentümer: link-arq implementiert link.cpp, frame.*, crc16.* und darf den private-Teil
// frei gestalten. Der public-Teil wird nur vom Lead geändert.
#pragma once
#include <cstdint>

#include "../common/config.hpp"
#include "../phy/phy.hpp"

class Link {
public:
    Link(const Config& cfg, Phy& phy);
    ~Link();

    // Ein Durchlauf: RX-Queue leeren und Rahmen auswerten, STDIN nicht blockierend lesen,
    // bei leerer TX-Queue nächsten Rahmen nach PROTOCOL.md 6.5 ablegen, Timeouts/Watchdogs prüfen.
    void step();

    // true, sobald das Programm enden soll (7.2 a–c oder Fehler 3/4).
    bool finished() const;
    // Exit-Code nach 7.5, gültig wenn finished().
    int exitCode() const;

    // Abschlussstatistik auf STDERR (Blöcke, Wiederholungen, CRC-Fehler, Bytes, Dauer).
    void printSummary() const;

private:
    // ---- frei gestaltbar durch link-arq ----
    struct Impl;
    Impl* impl_ = nullptr;
};
