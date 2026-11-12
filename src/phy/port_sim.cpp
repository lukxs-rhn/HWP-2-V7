// port_sim.cpp – Simulation des 1:1-Patchkabels zwischen zwei Prozessen auf einem Rechner
// (Build "hwp7_sim"). Beide Prozesse mappen dieselbe Datei (Config::sim_path, mmap, MAP_SHARED).
// Pro Seite gibt es dort zwei Bytes: DDRA und PORTA, genau wie am echten Board.
//
// Kabelmodell: Pin n der einen Seite ist mit Pin n der anderen verbunden.
//   treibt die eigene Seite den Pin (DDR=1)     -> Pegel = eigenes PORT-Bit
//   sonst treibt ihn die Gegenseite (DDR=1)     -> Pegel = PORT-Bit der Gegenseite
//   sonst (keiner treibt)                       -> eigenes PORT-Bit (1 = Pull-up, 0 = "offen" = 0)
// Fehlerinjektion sitzt NUR in readPort() (Empfangsseite), wie eine gestoerte Leitung:
//   sim_flip   : pro empfangenem Symbol (= Taktwechsel der Gegenseite) kippt mit dieser
//                W'keit ein Datenbit; die Verfaelschung bleibt bis zum naechsten Takt stehen,
//                alle Lesevorgaenge desselben Symbols sehen dasselbe (kein Flackern).
//   sim_glitch : pro Lesevorgang wird das Taktbit des Eingangs invertiert. Das erzeugt
//                falsche oder uebersehene Zuege = verschluckte/doppelte Symbole (Symbolschlupf).
//   sim_stale  : pro Lesevorgang liefert der Port den vorigen Lesewert (verzoegerter Eingang).
// sim_delay_us bildet die USB-Dauer eines Zugriffs nach (B15 ~1000 us).
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <cstdint>
#include <memory>
#include <random>
#include <string>

#include "port.hpp"

namespace {

struct SimShared {
    uint8_t ddr[2];     // DDRA je Seite (0 = A, 1 = B)
    uint8_t port[2];    // PORTA je Seite
    uint32_t pid[2];    // Prozess-ID je Seite (zum Erkennen liegengebliebener Zustaende)
    uint8_t pad[48];
};

inline uint8_t ld(const uint8_t* p) { return __atomic_load_n(p, __ATOMIC_SEQ_CST); }
inline void st(uint8_t* p, uint8_t v) { __atomic_store_n(p, v, __ATOMIC_SEQ_CST); }

class PortSim : public Port {
public:
    PortSim(const Config& cfg, int fd, SimShared* shm)
        : cfg_(cfg), fd_(fd), shm_(shm), own_(cfg.side_index()), oth_(1 - cfg.side_index()) {
        // Zustand der Gegenseite aus einem abgestuerzten frueheren Lauf aufraeumen.
        const uint32_t ppid = __atomic_load_n(&shm_->pid[oth_], __ATOMIC_SEQ_CST);
        if (ppid != 0 && kill(static_cast<pid_t>(ppid), 0) != 0 && errno == ESRCH) {
            st(&shm_->ddr[oth_], 0);
            st(&shm_->port[oth_], 0);
            __atomic_store_n(&shm_->pid[oth_], 0u, __ATOMIC_SEQ_CST);
        }
        // Eigener Zustand = Reset-Zustand des Boards (alles Eingang, PORT = 0).
        st(&shm_->ddr[own_], 0);
        st(&shm_->port[own_], 0);
        __atomic_store_n(&shm_->pid[own_], static_cast<uint32_t>(getpid()), __ATOMIC_SEQ_CST);

        peerShift_ = (own_ == 0) ? 4 : 0;       // Seite A empfaengt oben, B unten
        const uint64_t seed = cfg.sim_seed != 0
                                  ? static_cast<uint64_t>(cfg.sim_seed) * 7919u + static_cast<uint64_t>(own_) + 1
                                  : std::random_device{}();
        rng_.seed(seed);   // pro Seite verschieden, damit beide Richtungen unabhaengig gestoert werden
    }

    ~PortSim() override {
        release();
        __atomic_store_n(&shm_->pid[own_], 0u, __ATOMIC_SEQ_CST);
        munmap(shm_, sizeof(SimShared));
        close(fd_);
    }

    void setDirection(uint8_t ddr) override {
        released_ = false;
        st(&shm_->ddr[own_], ddr);
    }
    void writePort(uint8_t value) override {
        released_ = false;
        delay();
        st(&shm_->port[own_], value);
    }

    uint8_t readPort() override {
        delay();
        const uint8_t oddr = ld(&shm_->ddr[own_]), oport = ld(&shm_->port[own_]);
        const uint8_t pddr = ld(&shm_->ddr[oth_]), pport = ld(&shm_->port[oth_]);
        // Pegel je Pin nach dem Kabelmodell (siehe Kopf der Datei), bitweise berechnet.
        const uint8_t undriven = static_cast<uint8_t>((pddr & pport) | (~pddr & oport));
        uint8_t v = static_cast<uint8_t>((oddr & oport) | (~oddr & undriven));

        const int clkBit = peerShift_ + 3;
        const int clk = (v >> clkBit) & 1;
        if (clk != lastPeerClk_) {              // neues Symbol auf der Leitung
            lastPeerClk_ = clk;
            flipMask_ = 0;
            if (cfg_.sim_flip > 0.0 && uni() < cfg_.sim_flip)
                flipMask_ = static_cast<uint8_t>(1u << (peerShift_ + static_cast<int>(rng_() % 3)));
        }
        v ^= flipMask_;

        if (cfg_.sim_glitch > 0.0 && uni() < cfg_.sim_glitch) v ^= static_cast<uint8_t>(1u << clkBit);

        if (cfg_.sim_stale > 0.0 && haveLast_ && uni() < cfg_.sim_stale) v = last_;
        last_ = v;
        haveLast_ = true;
        return v;
    }

    // Wie am echten Board: DDRA = 0, PORTA = 0 (alle Pins hochohmig). Mehrfach aufrufbar.
    void release() override {
        if (released_) return;
        released_ = true;
        st(&shm_->ddr[own_], 0);
        st(&shm_->port[own_], 0);
    }
    const char* name() const override { return "SIM"; }

private:
    void delay() const {
        if (cfg_.sim_delay_us > 0) usleep(static_cast<useconds_t>(cfg_.sim_delay_us));
    }
    double uni() { return std::uniform_real_distribution<double>(0.0, 1.0)(rng_); }

    const Config& cfg_;
    int fd_;
    SimShared* shm_;
    int own_, oth_;
    int peerShift_ = 4;
    bool released_ = false;
    std::mt19937_64 rng_;
    int lastPeerClk_ = -1;
    uint8_t flipMask_ = 0;
    uint8_t last_ = 0;
    bool haveLast_ = false;
};

}  // namespace

std::unique_ptr<Port> makePort(const Config& cfg, std::string& err) {
    if (cfg.side != 'A' && cfg.side != 'B') {
        err = "Seite muss A oder B sein";
        return nullptr;
    }
    const int fd = open(cfg.sim_path.c_str(), O_RDWR | O_CREAT, 0666);
    if (fd < 0) {
        err = "kann " + cfg.sim_path + " nicht oeffnen";
        return nullptr;
    }
    struct stat sb;
    if (fstat(fd, &sb) != 0 || (static_cast<size_t>(sb.st_size) < sizeof(SimShared) &&
                                ftruncate(fd, sizeof(SimShared)) != 0)) {
        err = "kann " + cfg.sim_path + " nicht dimensionieren";
        close(fd);
        return nullptr;
    }
    void* m = mmap(nullptr, sizeof(SimShared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) {
        err = "mmap von " + cfg.sim_path + " fehlgeschlagen";
        close(fd);
        return nullptr;
    }
    return std::unique_ptr<Port>(new PortSim(cfg, fd, static_cast<SimShared*>(m)));
}
