// log.cpp – siehe log.hpp.
#include "log.hpp"

#include <cstdarg>
#include <cstdio>

namespace {
char g_side = '?';
int g_verbose = 1;
}

void logInit(char side, int verbose) {
    g_side = side;
    g_verbose = verbose;
}

void logMsg(int level, const char* fmt, ...) {
    if (level > g_verbose) return;
    // Eine Zeile mit einem einzigen fprintf-Aufruf, damit Zeilen nicht zerreißen.
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::fprintf(stderr, "[%c] %s\n", g_side, buf);
}
