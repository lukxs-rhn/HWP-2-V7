// log.hpp – alle Meldungen gehen auf STDERR, nie auf STDOUT (harte Regel).
// Jede Zeile beginnt mit "[A]" bzw. "[B]" (PROTOCOL.md 7.6).
//
// Stufen: LOG_MUST (Pflichtmeldungen 7.6, immer), LOG_INFO (verbose>=1), LOG_DEBUG (verbose>=2).
// Eigentümer: Lead.
#pragma once

enum LogLevel { LOG_MUST = 0, LOG_INFO = 1, LOG_DEBUG = 2 };

void logInit(char side, int verbose);
void logMsg(int level, const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
