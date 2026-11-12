// config.cpp – Parser für Kommandozeile und Konfigurationsdatei. Siehe config.hpp.
#include "config.hpp"

#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <vector>

namespace {

enum class Kind { Int, Double, String };

struct Entry {
    const char* name;
    Kind kind;
    void* ptr;
};

std::vector<Entry> table(Config& c) {
    return {
        {"t_poll_us", Kind::Int, &c.t_poll_us},
        {"t_setup_us", Kind::Int, &c.t_setup_us},
        {"t_symbol_min_us", Kind::Int, &c.t_symbol_min_us},
        {"rx_confirm_reads", Kind::Int, &c.rx_confirm_reads},
        {"n_lock", Kind::Int, &c.n_lock},
        {"fill_char", Kind::Int, &c.fill_char},
        {"plausibility", Kind::Int, &c.plausibility},
        {"max_payload", Kind::Int, &c.max_payload},
        {"t_ack_chars", Kind::Int, &c.t_ack_chars},
        {"max_retries", Kind::Int, &c.max_retries},
        {"t_done_repeat_chars", Kind::Int, &c.t_done_repeat_chars},
        {"t_linger_chars", Kind::Int, &c.t_linger_chars},
        {"n_tail_fill", Kind::Int, &c.n_tail_fill},
        {"t_done_stall_ms", Kind::Int, &c.t_done_stall_ms},
        {"t_link_dead_ms", Kind::Int, &c.t_link_dead_ms},
        {"verbose", Kind::Int, &c.verbose},
        {"sim_path", Kind::String, &c.sim_path},
        {"sim_delay_us", Kind::Int, &c.sim_delay_us},
        {"sim_flip", Kind::Double, &c.sim_flip},
        {"sim_glitch", Kind::Double, &c.sim_glitch},
        {"sim_stale", Kind::Double, &c.sim_stale},
        {"sim_seed", Kind::Int, &c.sim_seed},
    };
}

std::string lower(std::string s) {
    for (auto& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

bool setValue(Config& c, const std::string& rawName, const std::string& value, std::string& err) {
    std::string name = lower(trim(rawName));
    std::string v = trim(value);
    for (const auto& e : table(c)) {
        if (name != e.name) continue;
        char* end = nullptr;
        switch (e.kind) {
        case Kind::Int: {
            errno = 0;
            long x = std::strtol(v.c_str(), &end, 0);   // 0 -> erlaubt auch 0x7E
            if (v.empty() || *end || errno == ERANGE || x < INT_MIN || x > INT_MAX) {
                err = "ungueltiger Wert fuer " + name + ": " + v; return false;
            }
            *static_cast<int*>(e.ptr) = static_cast<int>(x);
            return true;
        }
        case Kind::Double: {
            double x = std::strtod(v.c_str(), &end);
            if (v.empty() || *end) { err = "ungueltiger Wert fuer " + name + ": " + v; return false; }
            *static_cast<double*>(e.ptr) = x;
            return true;
        }
        case Kind::String:
            *static_cast<std::string*>(e.ptr) = v;
            return true;
        }
    }
    err = "unbekannter Parameter: " + name;
    return false;
}

bool loadFile(Config& c, const std::string& path, std::string& err) {
    std::ifstream in(path);
    if (!in) { err = "Konfigurationsdatei nicht lesbar: " + path; return false; }
    std::string line;
    int no = 0;
    while (std::getline(in, line)) {
        ++no;
        auto hash = line.find('#');
        if (hash != std::string::npos) line.erase(hash);
        line = trim(line);
        if (line.empty()) continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) {
            err = path + ":" + std::to_string(no) + ": erwartet name = wert";
            return false;
        }
        if (!setValue(c, line.substr(0, eq), line.substr(eq + 1), err)) {
            err = path + ":" + std::to_string(no) + ": " + err;
            return false;
        }
    }
    return true;
}

bool validate(const Config& c, std::string& err) {
    if (c.side != 'A' && c.side != 'B') { err = "Seite muss A oder B sein"; return false; }
    if (c.max_payload < 1 || c.max_payload > 255) { err = "max_payload muss 1..255 sein"; return false; }
    if (c.rx_confirm_reads < 1) { err = "rx_confirm_reads muss >= 1 sein"; return false; }
    if (c.n_lock < 1) { err = "n_lock muss >= 1 sein"; return false; }
    if (c.fill_char < 0 || c.fill_char > 255) { err = "fill_char muss 0..255 sein"; return false; }
    if (c.t_ack_chars < c.max_frame_chars()) {
        err = "t_ack_chars muss >= max_frame_chars (" + std::to_string(c.max_frame_chars()) + ") sein";
        return false;
    }
    if (c.t_poll_us < 0 || c.t_setup_us < 0 || c.t_symbol_min_us < 0 || c.sim_delay_us < 0) {
        err = "Zeiten duerfen nicht negativ sein";
        return false;
    }
    // Layer-2-Konstanten werden in link.cpp zu uint64_t gewandelt: negative Werte wuerden
    // riesig und Timeouts/Watchdogs nie ausloesen. Deshalb hier ablehnen.
    if (c.max_retries < 0 || c.t_done_repeat_chars < 1 || c.t_linger_chars < 0 ||
        c.n_tail_fill < 0 || c.t_done_stall_ms < 0 || c.t_link_dead_ms < 1) {
        err = "max_retries, t_linger_chars, n_tail_fill, t_done_stall_ms muessen >= 0 sein; "
              "t_done_repeat_chars und t_link_dead_ms >= 1";
        return false;
    }
    if (c.sim_flip < 0.0 || c.sim_flip > 1.0 || c.sim_glitch < 0.0 || c.sim_glitch > 1.0 ||
        c.sim_stale < 0.0 || c.sim_stale > 1.0) {
        err = "sim_flip, sim_glitch, sim_stale muessen in 0..1 liegen";
        return false;
    }
    return true;
}

} // namespace

bool parseArgs(int argc, char** argv, Config& cfg, std::string& err) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "A" || a == "a" || a == "B" || a == "b") {
            cfg.side = static_cast<char>(std::toupper(static_cast<unsigned char>(a[0])));
        } else if (a.rfind("--", 0) == 0) {
            auto eq = a.find('=');
            if (eq == std::string::npos) { err = "erwartet --name=wert: " + a; return false; }
            std::string name = lower(a.substr(2, eq - 2));
            std::string value = a.substr(eq + 1);
            if (name == "config") {
                if (!loadFile(cfg, value, err)) return false;
            } else if (!setValue(cfg, name, value, err)) {
                return false;
            }
        } else {
            err = "unbekanntes Argument: " + a;
            return false;
        }
    }
    return validate(cfg, err);
}

void printConfig(const Config& cfg, std::FILE* out) {
    Config copy = cfg;   // table() braucht nicht-const Zeiger, wir lesen nur
    std::fprintf(out, "side=%c", cfg.side);
    for (const auto& e : table(copy)) {
        switch (e.kind) {
        case Kind::Int:    std::fprintf(out, " %s=%d", e.name, *static_cast<int*>(e.ptr)); break;
        case Kind::Double: std::fprintf(out, " %s=%g", e.name, *static_cast<double*>(e.ptr)); break;
        case Kind::String: std::fprintf(out, " %s=%s", e.name, static_cast<std::string*>(e.ptr)->c_str()); break;
        }
    }
    std::fprintf(out, " max_frame_chars=%d\n", cfg.max_frame_chars());
}

void printUsage(const char* prog, std::FILE* out) {
    std::fprintf(out,
        "Aufruf: %s A|B [--name=wert ...] [--config=datei]\n"
        "  liest STDIN, sendet zur Gegenseite, schreibt Empfangenes auf STDOUT.\n"
        "  Alle Konstanten aus PROTOCOL.md Abschnitt 8 sind als --name=wert einstellbar,\n"
        "  z. B. --t_poll_us=0 --max_payload=128 --verbose=2\n"
        "  Simulation: --sim_path=... --sim_delay_us=... --sim_flip=0.01 --sim_glitch=0.001\n",
        prog);
}
