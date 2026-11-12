// phy.cpp – Layer 1: Ping-Pong-Takt, 9-Bit-Zeichen aus 3 Symbolen, Einrasten ueber das Sync-Bit.
// (PROTOCOL.md Abschnitte 2, 3, 4). Ein einziger Thread, alle Portzugriffe laufen ueber Port.
#include "phy.hpp"

#include <chrono>
#include <cstring>
#include <exception>
#include <unistd.h>

#include "../common/log.hpp"

namespace {
using Clock = std::chrono::steady_clock;

int64_t usSince(Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t).count();
}
void sleepUs(int us) {
    if (us > 0) usleep(static_cast<useconds_t>(us));
}
}  // namespace

struct Phy::Impl {
    // ---- Konfiguration, einmal in open() berechnet ----
    int txShift = 0;        // Sende-Nibble: Bit 0 (A) bzw. Bit 4 (B)   (PROTOCOL 2.3)
    int rxShift = 4;        // Empfangs-Nibble: Bit 4 (A) bzw. Bit 0 (B)
    bool sideB = false;
    uint8_t ddr = 0;
    uint8_t fill = 0x7E;

    bool opened = false;
    bool failed = false;    // Portzugriff hat eine Ausnahme geworfen -> Port freigegeben, keine Zuege mehr

    // ---- Takt ----
    int clkOwn = 0;         // eigener Takt, interner Zustand (nicht zurueckgelesen), Start 0 (3.6)
    Clock::time_point lastEdge = Clock::now();   // Zeit des letzten eigenen Taktwechsels
    Clock::time_point lastTurn = Clock::now();

    // ---- TX ----
    RingBuf<uint8_t, Phy::TX_CAPACITY> tx;
    int txSymIdx = 0;       // naechstes zu sendendes Symbol des laufenden Zeichens (0..2)
    uint16_t txWord = 0;    // 9-Bit-Wort W = (F<<8)|b des laufenden Zeichens
    bool txCurFill = false; // laufendes Zeichen ist ein Fuellzeichen
    int txF = 0;            // Sync-Bit des NAECHSTEN Zeichens, wechselt pro Zeichen (4.2)

    // ---- RX ----
    RingBuf<uint16_t, Phy::RX_CAPACITY> rx;
    bool ovfPending = false;      // Queue war voll: SYNC_LOST muss noch eingetragen werden
    uint64_t rxIdx = 0;           // laufende Nummer i des empfangenen Symbols
    int prevF[3] = {0, 0, 0};     // f_(i-3) je Phase
    bool havePrev[3] = {false, false, false};
    int cnt[3] = {0, 0, 0};       // c[p]: Wechsel in Folge je Phase (4.3)
    bool locked = false;
    int lockPhase = 0;            // L
    bool charValid = false;       // aktuelles Zeichen hat gueltigen Anfang (Phase L, Wechsel ok)
    uint8_t s0 = 0, s1 = 0;       // bereits empfangene Symbole des laufenden Zeichens

    PhyStats st;

    // ---------------------------------------------------------------- Pegel <-> Symbol
    // PORTA-Wert: Eingangs-Nibble immer 1 (Pull-up, 2.3), Sende-Nibble = CLK<<3 | sym.
    uint8_t portValue(int clk, uint8_t sym) const {
        return static_cast<uint8_t>((0xF << rxShift) | (((clk << 3) | (sym & 7)) << txShift));
    }
    uint8_t rxNibble(uint8_t raw) const { return (raw >> rxShift) & 0xF; }   // Bit3 = CLK, Bit2..0 = Symbol

    // ---------------------------------------------------------------- RX-Queue
    void pushRx(uint16_t e) {
        if (ovfPending) {
            // Nach einem Ueberlauf zuerst SYNC_LOST eintragen (Layer 2 verwirft den Rahmen),
            // erst danach wieder normale Eintraege.
            if (!rx.push(RX_SYNC_LOST)) return;   // immer noch voll -> Eintrag geht verloren
            ovfPending = false;
        }
        if (!rx.push(e)) {
            ovfPending = true;
            ++st.rxOverflow;
        }
    }

    // ---------------------------------------------------------------- Zeichenaufbau (RX)
    void rxSymbol(uint8_t s) {
        const int p = static_cast<int>(rxIdx % 3);
        const int f = (s >> 2) & 1;
        ++rxIdx;

        // c[p]: Wechsel des Sync-Bits gegenueber dem Symbol 3 davor (4.3). Laeuft immer weiter.
        if (havePrev[p]) {
            if (f != prevF[p]) {
                if (cnt[p] < (1 << 20)) ++cnt[p];
            } else {
                cnt[p] = 0;
            }
        }
        prevF[p] = f;
        havePrev[p] = true;

        if (!locked) {
            // Einrasten: Phase mit dem groessten Zaehler >= N_LOCK gewinnt (4.3).
            // cnt[p] aendert sich nur im eigenen Phasen-Symbol, also rastet man genau auf dem
            // Sync-Symbol der Phase ein, das Zeichen kann sofort mit zusammengebaut werden.
            int best = -1;
            for (int q = 0; q < 3; ++q) {
                if (cnt[q] >= cfgNLock && (best < 0 || cnt[q] > cnt[best])) best = q;
            }
            if (best < 0) return;
            locked = true;
            lockPhase = best;
            charValid = false;
            pushRx(RX_SYNC_OK);
            logMsg(LOG_INFO, "Layer 1: Zeichensynchronisation eingerastet (Phase %d)", best);
            if (p == best) {            // aktuelles Symbol ist der Zeichenanfang
                s0 = s;
                charValid = true;
            }
            return;
        }

        // Eingerastet.
        if (p == lockPhase) {
            if (cnt[p] == 0) {          // Wechselmuster gebrochen -> Synchronisation verloren (4.4)
                locked = false;
                charValid = false;
                ++st.syncLost;
                pushRx(RX_SYNC_LOST);
                logMsg(LOG_INFO, "Layer 1: SYNC_LOST (Sync-Bit wechselt nicht mehr), rastet neu ein");
                return;
            }
            s0 = s;                     // Symbol 0 = F d7 d6, F gehoert nicht zu den Nutzdaten
            charValid = true;
        } else if (p == (lockPhase + 1) % 3) {
            s1 = s;
        } else {                        // letztes Symbol des Zeichens: d2 d1 d0
            if (charValid) {
                const uint8_t b = static_cast<uint8_t>(((s0 & 3) << 6) | ((s1 & 7) << 3) | (s & 7));
                ++st.rxChars;
                pushRx(b);
            }
            charValid = false;
        }
    }

    // ---------------------------------------------------------------- Zeichenaufbau (TX)
    uint8_t nextTxSymbol() {
        if (txSymIdx == 0) {            // Zeichengrenze: naechstes Byte aus der Queue oder Fuellzeichen
            uint8_t b;
            if (tx.pop(b)) {
                txCurFill = false;
            } else {
                b = fill;
                txCurFill = true;
            }
            txWord = static_cast<uint16_t>((txF << 8) | b);
            txF ^= 1;                   // Sync-Bit wechselt bei JEDEM Zeichen, auch Fuellzeichen (4.2)
        }
        // Symbol k = (W >> (6 - 3k)) & 7, MSB zuerst (4.1)
        const uint8_t sym = (txWord >> (6 - 3 * txSymIdx)) & 7;
        return sym;
    }
    void txSymbolSent() {
        if (++txSymIdx == 3) {
            txSymIdx = 0;
            ++st.txChars;
            if (txCurFill) ++st.txFill;
        }
    }

    int cfgNLock = 8;
};

// ==================================================================================== Phy

Phy::Phy(const Config& cfg, Port& port) : cfg_(cfg), port_(port), impl_(new Impl) {}

Phy::~Phy() {
    close();
    delete impl_;
    impl_ = nullptr;
}

bool Phy::open(std::string& err) {
    Impl& d = *impl_;
    if (d.opened) return true;
    if (cfg_.side != 'A' && cfg_.side != 'B') {
        err = "Seite muss A oder B sein";
        return false;
    }
    d.sideB = (cfg_.side == 'B');
    d.txShift = d.sideB ? 4 : 0;
    d.rxShift = d.sideB ? 0 : 4;
    d.ddr = static_cast<uint8_t>(0xF << d.txShift);          // A: 0x0F, B: 0xF0 (2.3)
    d.fill = static_cast<uint8_t>(cfg_.fill_char & 0xFF);
    d.cfgNLock = cfg_.n_lock < 1 ? 1 : cfg_.n_lock;

    try {
        // Plausibilitaetspruefung (2.3): alle Pins Eingang mit Pull-up, eigenen CLK-Pin lesen.
        // Liest man dort 0, treibt ihn schon jemand (beide Boards mit derselben Seite gestartet).
        if (cfg_.plausibility) {
            port_.setDirection(0x00);
            port_.writePort(0xFF);
            usleep(2000);                                     // Pull-ups einschwingen lassen
            const uint8_t raw = port_.readPort();
            const int clkBit = d.txShift + 3;
            if (((raw >> clkBit) & 1) == 0) {
                port_.release();
                err = "eigene Taktleitung wird schon getrieben (beide Boards mit gleicher Seite "
                      "gestartet oder Kabel/Port gestoert?)";
                return false;
            }
        }
        // Reihenfolge (2.3): ERST Ruhewert in PORTA (CLK=0, sym=0, Pull-ups an), DANN DDRA.
        // So gibt es keinen Moment, in dem ein Ausgang mit unbestimmtem Pegel treibt.
        port_.writePort(d.portValue(0, 0));
        port_.setDirection(d.ddr);
        (void)port_.readPort();                               // einmal PINA lesen (2.3)
    } catch (const std::exception& e) {
        try { port_.release(); } catch (...) {}
        err = std::string("Portzugriff fehlgeschlagen: ") + e.what();
        return false;
    } catch (...) {
        try { port_.release(); } catch (...) {}
        err = "Portzugriff fehlgeschlagen (unbekannte Ausnahme)";
        return false;
    }

    d.clkOwn = 0;
    d.lastEdge = d.lastTurn = Clock::now();
    d.opened = true;
    return true;
}

void Phy::close() {
    if (!impl_) return;
    // Auch nach Fehlern aufrufbar. release() setzt DDRA=0 und PORTA=0 (alle Pins hochohmig, 2.3).
    // Ausnahmen verschlucken, damit der Port in jedem Fall so weit wie moeglich freigegeben wird.
    try { port_.release(); } catch (...) {}
    impl_->opened = false;
}

bool Phy::step() {
    Impl& d = *impl_;
    if (!d.opened) {
        sleepUs(cfg_.t_poll_us > 0 ? cfg_.t_poll_us : 1000);   // kein Busy-Loop nach Fehler/close
        return false;
    }

    try {
        // 1. PINA lesen. Dieser eine Lesevorgang liefert Takt UND Symbol (3.2 Punkt 1).
        uint8_t nib = d.rxNibble(port_.readPort());
        const int clkRx = nib >> 3;
        // Seite A ist am Zug, wenn CLK_own == CLK_rx; Seite B, wenn sie verschieden sind (3.2).
        bool myTurn = ((d.clkOwn == clkRx) != d.sideB);

        // Optionale Entprellung (3.4): weitere Lesevorgaenge muessen dasselbe Nibble liefern.
        if (myTurn) {
            for (int k = 1; k < cfg_.rx_confirm_reads; ++k) {
                if (d.rxNibble(port_.readPort()) != nib) { myTurn = false; break; }
            }
        }

        if (!myTurn) {
            ++d.st.idleReads;
            sleepUs(cfg_.t_poll_us);        // keine Bursts: Pause nach Lesen ohne Zug (3.5)
            return false;
        }

        // 2. Empfangenes Symbol verarbeiten (stammt aus dem Lesevorgang, der den Zug erkannte).
        d.rxSymbol(nib & 7);

        // 3. Sendesymbol bestimmen (naechstes Symbol des Zeichens oder Fuellzeichen).
        const uint8_t sym = d.nextTxSymbol();

        // Zeitlupe fuer den Analyser: Mindestabstand zwischen zwei eigenen Taktwechseln.
        if (cfg_.t_symbol_min_us > 0) {
            const int64_t el = usSince(d.lastEdge);
            if (el < cfg_.t_symbol_min_us) sleepUs(static_cast<int>(cfg_.t_symbol_min_us - el));
        }

        // Schreibzugriff 1: nur die DATEN aendern, Takt bleibt (3.2 Punkt 2). Am Analyser:
        // D0..D2 wechseln hier, die Taktleitung steht noch.
        port_.writePort(d.portValue(d.clkOwn, sym));
        // Optional T_SETUP_US Reserve zwischen Daten und Takt (Standard 0; der zweite USB-Zugriff
        // liefert die Setup-Zeit von selbst, 3.4).
        sleepUs(cfg_.t_setup_us);
        // Schreibzugriff 2: TAKT umschalten, Daten unveraendert. Dieser Pegelwechsel ist die
        // Abtastflanke fuer die Gegenseite und uebergibt ihr den Zug.
        d.clkOwn ^= 1;
        port_.writePort(d.portValue(d.clkOwn, sym));

        d.lastEdge = d.lastTurn = Clock::now();
        d.txSymbolSent();
        ++d.st.turns;
        return true;
    } catch (const std::exception& e) {
        logMsg(LOG_MUST, "Layer 1: Portzugriff fehlgeschlagen: %s (Port wird freigegeben)", e.what());
    } catch (...) {
        logMsg(LOG_MUST, "Layer 1: Portzugriff fehlgeschlagen (Port wird freigegeben)");
    }
    d.failed = true;
    close();
    return false;
}

bool Phy::txPush(const uint8_t* data, std::size_t n) {
    Impl& d = *impl_;
    if (d.tx.free() < n) return false;      // alles oder nichts (5.4)
    for (std::size_t i = 0; i < n; ++i) d.tx.push(data[i]);
    return true;
}

std::size_t Phy::txFree() const { return impl_->tx.free(); }
bool Phy::txEmpty() const { return impl_->tx.empty(); }

bool Phy::txIdle() const {
    const Impl& d = *impl_;
    // Zeichen "in Arbeit" = angefangen (Symbol 1 oder 2 steht noch aus) und kein Fuellzeichen.
    const bool busy = d.txSymIdx != 0 && !d.txCurFill;
    return d.tx.empty() && !busy;
}

bool Phy::rxPop(uint16_t& entry) { return impl_->rx.pop(entry); }

uint64_t Phy::txCharCount() const { return impl_->st.txChars; }

uint64_t Phy::msSinceLastTurn() const {
    return static_cast<uint64_t>(usSince(impl_->lastTurn) / 1000);
}

const PhyStats& Phy::stats() const { return impl_->st; }

bool Phy::failed() const { return impl_->failed; }
