// exitcodes.hpp – Exit-Codes nach PROTOCOL.md 7.5. Eigentümer: Lead.
#pragma once

enum ExitCode {
    EXIT_OK_DONE     = 0,    // beide Richtungen vollständig
    EXIT_USAGE       = 1,    // Aufruffehler
    EXIT_HW          = 2,    // B15/Simulation nicht erreichbar, Plausibilitätsprüfung fehlgeschlagen
    EXIT_RETRIES     = 3,    // MAX_RETRIES überschritten
    EXIT_LINK_DEAD   = 4,    // Verbindung verloren (T_LINK_DEAD_MS)
    EXIT_SIGNAL      = 130,  // Ctrl+C / SIGTERM
};
