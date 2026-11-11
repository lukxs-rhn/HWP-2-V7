// port.hpp – VERBINDLICHE Schnittstelle: Hardware-Abstraktion unterhalb von Layer 1
// (PROTOCOL.md 11.2). Genau zwei Implementierungen:
//   port_b15.cpp  – echtes B15 über PortA (Build "hwp7", linkt -lb15fdrv)
//   port_sim.cpp  – Simulation zweier Prozesse über eine gemeinsame Datei (Build "hwp7_sim"),
//                   inklusive Fehlerinjektion (Config::sim_*)
// Es wird immer genau eine der beiden Dateien gelinkt; beide definieren makePort().
//
// Eigentümer: b15-phy (Implementierungen). Die Signaturen hier ändert nur der Lead.
#pragma once
#include <cstdint>
#include <memory>
#include <string>

#include "../common/config.hpp"

class Port {
public:
    virtual ~Port() = default;

    // Datenrichtung setzen (entspricht DDRA). Bit = 1 -> Ausgang.
    virtual void setDirection(uint8_t ddr) = 0;
    // Ausgangsregister schreiben (entspricht PORTA; Eingangsbits = 1 -> Pull-up).
    virtual void writePort(uint8_t value) = 0;
    // Pins lesen (entspricht PINA).
    virtual uint8_t readPort() = 0;
    // Port freigeben: DDRA = 0, PORTA = 0. Muss mehrfach aufrufbar sein.
    virtual void release() = 0;
    // Kurzname für Logmeldungen ("B15" / "SIM").
    virtual const char* name() const = 0;
};

// Erzeugt die (einzige) im Build vorhandene Implementierung. nullptr + err bei Fehler.
std::unique_ptr<Port> makePort(const Config& cfg, std::string& err);
