// main.cpp – Einstieg: Parameter, Port, Hauptschleife, sauberes Beenden.
//
// Ein einziger Thread (PROTOCOL.md 11.2): phy.step() -> link.step() im Wechsel.
// Dadurch greift automatisch nur dieser Thread auf das B15 zu.
// Eigentümer: Lead.
#include <csignal>
#include <cstdio>
#include <string>

#include "common/config.hpp"
#include "common/exitcodes.hpp"
#include "common/log.hpp"
#include "link/link.hpp"
#include "phy/phy.hpp"
#include "phy/port.hpp"

namespace {
volatile std::sig_atomic_t g_stop = 0;
extern "C" void onSignal(int) { g_stop = 1; }   // nur Flag setzen, Aufräumen im Hauptthread
}

int main(int argc, char** argv) {
    Config cfg;
    std::string err;
    if (!parseArgs(argc, argv, cfg, err)) {
        std::fprintf(stderr, "Fehler: %s\n", err.c_str());
        printUsage(argv[0], stderr);
        return EXIT_USAGE;
    }
    logInit(cfg.side, cfg.verbose);

    // Ctrl+C / SIGTERM: Schleife verlassen, Port freigeben (7.3).
    // SIGPIPE ignorieren: ein geschlossener STDOUT-Leser soll uns nicht ohne Aufräumen beenden.
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
#ifdef SIGPIPE
    std::signal(SIGPIPE, SIG_IGN);
#endif

    auto port = makePort(cfg, err);
    if (!port) {
        logMsg(LOG_MUST, "Port nicht verfuegbar: %s", err.c_str());
        return EXIT_HW;
    }

    Phy phy(cfg, *port);
    if (!phy.open(err)) {
        logMsg(LOG_MUST, "Initialisierung fehlgeschlagen: %s", err.c_str());
        phy.close();
        return EXIT_HW;
    }
    logMsg(LOG_MUST, "Start Seite %c, Port %s, DDRA=0x%02X", cfg.side, port->name(),
           cfg.side == 'A' ? 0x0F : 0xF0);
    std::fprintf(stderr, "[%c] Konfiguration: ", cfg.side);
    printConfig(cfg, stderr);

    Link link(cfg, phy);
    while (!g_stop && !link.finished() && !phy.failed()) {
        phy.step();
        link.step();
    }

    int code = g_stop ? EXIT_SIGNAL : link.finished() ? link.exitCode() : EXIT_HW;
    if (!g_stop && !link.finished()) logMsg(LOG_MUST, "B15-Zugriff fehlgeschlagen, Abbruch");
    if (g_stop) logMsg(LOG_MUST, "Abbruch durch Signal, gebe Port frei");
    link.printSummary();
    std::fflush(stdout);
    phy.close();
    logMsg(LOG_MUST, "Ende, Exit-Code %d", code);
    return code;
}
