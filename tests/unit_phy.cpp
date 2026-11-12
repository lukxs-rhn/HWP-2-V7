// tests/unit_phy.cpp - Layer-1-Test ohne Threads und ohne Zeit: zwei Phy-Instanzen im selben
// Prozess, verbunden ueber ein Speicher-"Kabel" (gleiches Modell wie port_sim.cpp), abwechselnd
// per step() weitergeschaltet. Deterministisch.
// Baut: g++ -std=c++17 -Wall -Wextra tests/unit_phy.cpp src/phy/phy.cpp src/common/log.cpp
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../src/phy/phy.hpp"

static int g_checks = 0, g_fail = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(c)) {                                                           \
            ++g_fail;                                                         \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
        }                                                                     \
    } while (0)

struct Cable {
    uint8_t ddr[2] = {0, 0};
    uint8_t port[2] = {0, 0};
};

class MemPort : public Port {
public:
    MemPort(Cable& c, int own) : c_(c), own_(own) {}
    void setDirection(uint8_t d) override {
        c_.ddr[own_] = d;
        log.push_back({'D', d});
    }
    void writePort(uint8_t v) override {
        c_.port[own_] = v;
        log.push_back({'W', v});
    }
    uint8_t readPort() override {
        ++reads;
        if (throwAtRead && reads >= throwAtRead) throw std::runtime_error("B15 weg");
        const int oth = 1 - own_;
        const uint8_t oddr = c_.ddr[own_], oport = c_.port[own_];
        const uint8_t pddr = c_.ddr[oth], pport = c_.port[oth];
        const uint8_t undriven = static_cast<uint8_t>((pddr & pport) | (~pddr & oport));
        uint8_t v = static_cast<uint8_t>((oddr & oport) | (~oddr & undriven));
        if (glitchAtRead && reads == glitchAtRead) v ^= static_cast<uint8_t>(0x08 << (own_ == 0 ? 4 : 0));
        return v;
    }
    void release() override {
        c_.ddr[own_] = 0;
        c_.port[own_] = 0;
        ++releases;
    }
    const char* name() const override { return "MEM"; }

    std::vector<std::pair<char, uint8_t>> log;
    unsigned long reads = 0, throwAtRead = 0, glitchAtRead = 0;
    int releases = 0;

private:
    Cable& c_;
    int own_;
};

struct Rig {
    Cable cable;
    Config ca, cb;
    MemPort pa, pb;
    Phy a, b;
    std::vector<uint16_t> rxA, rxB;
    Rig() : pa(cable, 0), pb(cable, 1), a(cfg(ca, 'A'), pa), b(cfg(cb, 'B'), pb) {}
    static Config& cfg(Config& c, char side) {
        c.side = side;
        c.t_poll_us = 0;
        c.t_setup_us = 0;
        c.t_symbol_min_us = 0;
        return c;
    }
    bool openBoth() {
        std::string e1, e2;
        const bool ok1 = a.open(e1), ok2 = b.open(e2);
        if (!ok1) std::printf("  open A: %s\n", e1.c_str());
        if (!ok2) std::printf("  open B: %s\n", e2.c_str());
        return ok1 && ok2;
    }
    void drain() {
        uint16_t e;
        while (a.rxPop(e)) rxA.push_back(e);
        while (b.rxPop(e)) rxB.push_back(e);
    }
    void pump(int iters) {
        for (int i = 0; i < iters; ++i) {
            a.step();
            b.step();
            drain();
        }
    }
    // B liest doppelt so oft: jeder zweite Lesevorgang von B findet keinen Zug (wie bei
    // schwankender USB-Dauer). Noetig, damit ein Glitch auf einen "Nicht-Zug"-Lesevorgang faellt.
    void pump2(int iters) {
        for (int i = 0; i < iters; ++i) {
            a.step();
            b.step();
            b.step();
            drain();
        }
    }
};

static bool contains(const std::vector<uint16_t>& v, uint16_t x, std::size_t from = 0) {
    for (std::size_t i = from; i < v.size(); ++i)
        if (v[i] == x) return true;
    return false;
}

// Datenbytes (ohne Ereignisse) ab Index 'from', fuehrende/folgende Fuellzeichen 0x7E entfernt
static std::vector<uint8_t> payloadOf(const std::vector<uint16_t>& v, std::size_t from) {
    std::vector<uint8_t> d;
    for (std::size_t i = from; i < v.size(); ++i)
        if (v[i] <= 0xFF) d.push_back(static_cast<uint8_t>(v[i]));
    std::size_t s = 0, e = d.size();
    while (s < e && d[s] == 0x7E) ++s;
    while (e > s && d[e - 1] == 0x7E) --e;
    return std::vector<uint8_t>(d.begin() + static_cast<long>(s), d.begin() + static_cast<long>(e));
}

static std::vector<uint8_t> makeData(int n, int mul) {
    std::vector<uint8_t> d(static_cast<std::size_t>(n));
    d.front() = 0x00;
    d.back() = 0x00;
    for (int i = 1; i + 1 < n; ++i) d[static_cast<std::size_t>(i)] = static_cast<uint8_t>((i * mul) & 0xFF);
    // Sonderzeichen sicher enthalten
    d[5] = 0x7E;
    d[6] = 0x7D;
    d[7] = 0xFF;
    return d;
}

static bool bothLocked(Rig& r) { return contains(r.rxA, RX_SYNC_OK) && contains(r.rxB, RX_SYNC_OK); }

static void testOpenAndOrdering() {
    std::printf("== Layer 1: Start (2.3), Schreibreihenfolge (3.2), Beispiel 9.2 ==\n");
    Rig r;
    CHECK(r.openBoth());
    // Start: Pull-up-Test (DDR 0, PORT FF), dann Ruhewert, dann DDRA (2.3)
    typedef std::pair<char, uint8_t> E;
    const std::vector<E> startA = {E('D', 0x00), E('W', 0xFF), E('W', 0xF0), E('D', 0x0F)};
    const std::vector<E> startB = {E('D', 0x00), E('W', 0xFF), E('W', 0x0F), E('D', 0xF0)};
    CHECK(r.pa.log == startA);
    CHECK(r.pb.log == startB);
    r.pa.log.clear();
    r.pb.log.clear();

    r.pump(300);
    // Erste Zuege: Fuellzeichen 0x7E mit F=0 -> Symbole 1,7,6 (PROTOCOL.md 4.1)
    const std::vector<uint8_t> expA = {0xF1, 0xF9, 0xFF, 0xF7, 0xF6, 0xFE};
    const std::vector<uint8_t> expB = {0x1F, 0x9F, 0xFF, 0x7F, 0x6F, 0xEF};
    bool okA = r.pa.log.size() >= 6, okB = r.pb.log.size() >= 6;
    for (int i = 0; i < 6 && okA && okB; ++i) {
        okA = okA && r.pa.log[static_cast<std::size_t>(i)] == E('W', expA[static_cast<std::size_t>(i)]);
        okB = okB && r.pb.log[static_cast<std::size_t>(i)] == E('W', expB[static_cast<std::size_t>(i)]);
    }
    CHECK(okA);
    CHECK(okB);

    // Pro Zug zwei Schreibzugriffe: erst Daten (Takt bleibt), dann nur der Takt wechselt
    bool order = true, pull = true;
    for (int side = 0; side < 2; ++side) {
        const auto& lg = side == 0 ? r.pa.log : r.pb.log;
        const uint8_t clk = side == 0 ? 0x08 : 0x80;
        const uint8_t rxMask = side == 0 ? 0xF0 : 0x0F;   // Empfangs-Nibble immer 1 (Pull-up)
        for (std::size_t k = 0; k + 1 < lg.size(); k += 2) {
            if ((lg[k].second ^ lg[k + 1].second) != clk) order = false;          // nur Takt unterscheidet sich
            if (k >= 2 && (lg[k].second & clk) != (lg[k - 1].second & clk)) order = false;  // Daten bei altem Takt
            if ((lg[k].second & rxMask) != rxMask || (lg[k + 1].second & rxMask) != rxMask) pull = false;
        }
    }
    CHECK(order);
    CHECK(pull);
    CHECK(r.pa.log.size() % 2 == 0);   // jeder Zug = genau 2 Schreibzugriffe
    CHECK(r.pb.log.size() % 2 == 0);
}

static void testTransfer() {
    std::printf("== Layer 1: Datenstrom in beide Richtungen, Queue-Regeln ==\n");
    Rig r;
    CHECK(r.openBoth());
    r.pump(3000);
    CHECK(bothLocked(r));
    bool onlyFill = true;
    for (uint16_t e : r.rxA) onlyFill = onlyFill && (e == RX_SYNC_OK || e == 0x7E);
    for (uint16_t e : r.rxB) onlyFill = onlyFill && (e == RX_SYNC_OK || e == 0x7E);
    CHECK(onlyFill);   // im Leerlauf kommen nur Fuellzeichen an, kein SYNC_LOST (4.4)
    CHECK(r.a.txIdle() && r.a.txEmpty());

    // all-or-nothing (5.4)
    const std::size_t freeBefore = r.a.txFree();
    CHECK(freeBefore == Phy::TX_CAPACITY);
    std::vector<uint8_t> tooBig(Phy::TX_CAPACITY + 1, 0x11);
    CHECK(!r.a.txPush(tooBig.data(), tooBig.size()));
    CHECK(r.a.txFree() == freeBefore && r.a.txEmpty());

    const auto dA = makeData(900, 7), dB = makeData(700, 13);
    const std::size_t markA = r.rxA.size(), markB = r.rxB.size();
    const uint64_t c0 = r.a.txCharCount();
    CHECK(r.a.txPush(dA.data(), dA.size()));
    CHECK(r.b.txPush(dB.data(), dB.size()));
    CHECK(r.a.txFree() == Phy::TX_CAPACITY - dA.size());
    CHECK(!r.a.txEmpty() && !r.a.txIdle());
    r.pump(6000);
    r.pump(300);
    CHECK(r.a.txEmpty() && r.a.txIdle() && r.b.txEmpty());
    CHECK(r.a.txCharCount() >= c0 + dA.size());
    CHECK(payloadOf(r.rxB, markB) == dA);   // A -> B komplett, in Ordnung, binaer sauber (7E, 7D, 00, FF)
    CHECK(payloadOf(r.rxA, markA) == dB);   // B -> A gleichzeitig
    CHECK(!contains(r.rxA, RX_SYNC_LOST, markA) && !contains(r.rxB, RX_SYNC_LOST, markB));

    // Statistik plausibel
    CHECK(r.a.stats().turns == r.b.stats().turns || r.a.stats().turns + 1 == r.b.stats().turns ||
          r.b.stats().turns + 1 == r.a.stats().turns);

    // Freigabe (2.3): DDRA = 0, PORTA = 0, idempotent
    r.a.close();
    CHECK(r.cable.ddr[0] == 0 && r.cable.port[0] == 0);
    r.a.close();
    CHECK(r.pa.releases >= 1);
    CHECK(!r.a.step());   // nach close() keine Zuege mehr
    CHECK(r.cable.ddr[0] == 0 && r.cable.port[0] == 0);
    r.b.close();
}

// Ein einzelner verfaelschter Takt-Lesewert -> Symbolschlupf -> SYNC_LOST -> Wieder-Einrasten -> Daten ok
struct GlitchResult { bool sawLost; bool relocked; bool dataOk; };
static GlitchResult glitchTrial(unsigned long atRead) {
    Rig r;
    r.pb.glitchAtRead = atRead;
    GlitchResult g = {false, false, false};
    if (!r.openBoth()) return g;
    r.pump2(1500);
    r.pump(4000);
    g.sawLost = contains(r.rxA, RX_SYNC_LOST) || contains(r.rxB, RX_SYNC_LOST);
    // Zuletzt muss jede Seite wieder eingerastet sein: letztes Ereignis (kein Datenbyte) ist SYNC_OK
    auto lastEv = [](const std::vector<uint16_t>& v) {
        uint16_t e = 0;
        for (uint16_t x : v) if (x > 0xFF) e = x;
        return e;
    };
    g.relocked = lastEv(r.rxA) == RX_SYNC_OK && lastEv(r.rxB) == RX_SYNC_OK;
    const auto dA = makeData(300, 5), dB = makeData(200, 11);
    const std::size_t mA = r.rxA.size(), mB = r.rxB.size();
    r.a.txPush(dA.data(), dA.size());
    r.b.txPush(dB.data(), dB.size());
    r.pump(3000);
    g.dataOk = payloadOf(r.rxB, mB) == dA && payloadOf(r.rxA, mA) == dB;
    return g;
}

static void testGlitchRecovery() {
    std::printf("== Layer 1: Symbolschlupf -> SYNC_LOST -> neu einrasten (4.4) ==\n");
    int lost = 0;
    bool allRelocked = true, allData = true;
    for (unsigned long at = 1500; at < 1512; ++at) {
        GlitchResult g = glitchTrial(at);
        if (g.sawLost) ++lost;
        allRelocked = allRelocked && g.relocked;
        allData = allData && g.dataOk;
    }
    CHECK(lost >= 1);          // mindestens eine der Stoerungen fuehrt sichtbar zu SYNC_LOST
    CHECK(allRelocked);        // jede Stoerung wird ueberwunden
    CHECK(allData);            // und danach kommen Daten korrekt an
}

static void testPlausibility() {
    std::printf("== Layer 1: Plausibilitaetspruefung (2.3) und Portausfall ==\n");
    {
        // Gegenstelle treibt unsere Taktleitung (PA3) auf 0 -> open() muss scheitern, Port freigeben
        Cable c;
        c.ddr[1] = 0x08;
        c.port[1] = 0x00;
        Config cfg;
        cfg.side = 'A';
        MemPort p(c, 0);
        Phy phy(cfg, p);
        std::string err;
        CHECK(!phy.open(err));
        CHECK(!err.empty());
        CHECK(p.releases >= 1 && c.ddr[0] == 0 && c.port[0] == 0);
    }
    {
        // plausibility=0 schaltet die Pruefung ab
        Cable c;
        c.ddr[1] = 0x08;
        c.port[1] = 0x00;
        Config cfg;
        cfg.side = 'A';
        cfg.plausibility = 0;
        MemPort p(c, 0);
        Phy phy(cfg, p);
        std::string err;
        CHECK(phy.open(err));
        phy.close();
    }
    {
        // Port wirft Ausnahme im Betrieb -> failed(), Port freigegeben, kein Absturz
        Rig r;
        CHECK(r.openBoth());
        r.pump(50);
        r.pa.throwAtRead = r.pa.reads + 3;
        for (int i = 0; i < 20; ++i) {
            r.a.step();
            r.b.step();
        }
        CHECK(r.a.failed());
        CHECK(r.pa.releases >= 1 && r.cable.ddr[0] == 0 && r.cable.port[0] == 0);
        CHECK(!r.a.step());
    }
    {
        // Falsche Seite
        Cable c;
        Config cfg;
        cfg.side = 'X';
        MemPort p(c, 0);
        Phy phy(cfg, p);
        std::string err;
        CHECK(!phy.open(err));
    }
}

int main() {
    testOpenAndOrdering();
    testTransfer();
    testGlitchRecovery();
    testPlausibility();
    std::printf("unit_phy: %d Pruefungen, %d fehlgeschlagen\n", g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}
