// port_b15.cpp – Port-Implementierung fuer das echte B15 (Build "hwp7", linkt -lb15fdrv).
// Duenne Huelle um B15F::setRegister/getRegister auf DDRA/PORTA/PINA. Kein eigener Thread:
// die B15-Funktionen sind nicht threadsicher, deshalb ruft nur der Hauptthread (ueber Phy) auf.
#include <unistd.h>

#include <exception>
#include <memory>
#include <string>

#include <b15f/b15f.h>

#include "port.hpp"

namespace {

// Das B15 haengt auf beiden Laborrechnern an /dev/ttyUSB0 (Vorgabe).
constexpr const char* B15_TTY = "/dev/ttyUSB0";

class PortB15 : public Port {
public:
    explicit PortB15(B15F& drv) : drv_(drv) {}
    ~PortB15() override { release(); }

    void setDirection(uint8_t ddr) override {
        released_ = false;
        drv_.setRegister(&DDRA, ddr);
    }
    void writePort(uint8_t value) override {
        released_ = false;
        drv_.setRegister(&PORTA, value);
    }
    uint8_t readPort() override { return drv_.getRegister(&PINA); }

    // Reset-Zustand herstellen: erst alle Pins hochohmig (DDRA = 0), dann PORTA = 0 (PROTOCOL 2.3).
    // Mehrfach aufrufbar; nur beim ersten Mal wird wirklich geschrieben.
    void release() override {
        if (released_) return;
        released_ = true;
        try {
            drv_.setRegister(&DDRA, 0x00);
            drv_.setRegister(&PORTA, 0x00);
        } catch (...) {
            // Beim Aufraeumen nichts mehr werfen.
        }
    }
    const char* name() const override { return "B15"; }

private:
    B15F& drv_;
    bool released_ = false;
};

}  // namespace

std::unique_ptr<Port> makePort(const Config& /*cfg*/, std::string& err) {
    // Vorab pruefen, ob das Geraet da ist: B15F::getInstance() kann bei fehlendem Board
    // mit einer wenig sprechenden Fehlermeldung abbrechen.
    if (access(B15_TTY, R_OK | W_OK) != 0) {
        err = std::string(B15_TTY) + " nicht lesbar/schreibbar (B15 nicht angesteckt oder keine Rechte?)";
        return nullptr;
    }
    try {
        B15F& drv = B15F::getInstance();
        return std::unique_ptr<Port>(new PortB15(drv));
    } catch (const std::exception& e) {
        err = std::string("B15F::getInstance() fehlgeschlagen: ") + e.what();
    } catch (...) {
        err = "B15F::getInstance() fehlgeschlagen (unbekannte Ausnahme)";
    }
    return nullptr;
}
