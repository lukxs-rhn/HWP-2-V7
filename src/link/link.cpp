// link.cpp – Layer 2/3: Rahmen, Stop-and-Wait-ARQ je Richtung, EOF/DONE (PROTOCOL.md 5-7).
// Eigentümer: link-arq. Nutzt nur die public-Schnittstelle von Phy. Ein Thread, kein Blockieren
// (STDIN per poll() mit Timeout 0).
#include "link.hpp"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>

#include <poll.h>
#include <unistd.h>

#include "../common/exitcodes.hpp"
#include "../common/log.hpp"
#include "crc16.hpp"
#include "frame.hpp"

namespace {
using Clock = std::chrono::steady_clock;

int64_t msSince(Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t).count();
}

struct Stats {
    uint64_t blocksSent = 0;      // bestätigte DATA-Blöcke
    uint64_t bytesSent = 0;       // bestätigte Nutzbytes
    uint64_t blocksRecv = 0;      // angenommene DATA-Blöcke
    uint64_t bytesRecv = 0;
    uint64_t retxNak = 0;
    uint64_t retxTimeout = 0;
    uint64_t badFrames = 0;       // CRC-/Formatfehler
    uint64_t dropped = 0;         // ohne NAK verworfen
    uint64_t duplicates = 0;
    uint64_t protoErrors = 0;
    uint64_t nakSent = 0;
    uint64_t ackSent = 0;
    uint64_t syncLost = 0;
    uint64_t framesSent = 0;
    uint64_t framesRecv = 0;
};
}  // namespace

struct Link::Impl {
    const Config& cfg;
    Phy& phy;
    FrameParser parser;
    int maxPay;

    // ---- Sender (eigene Richtung) ----
    uint8_t txSeq = 0;
    bool hasOut = false;          // offener, unbestätigter Rahmen
    bool pendingFirst = false;    // offener Rahmen wurde noch nie in die Queue gelegt
    Frame out;
    bool inFlight = false;        // offener Rahmen steckt (noch) in der TX-Queue
    bool retxDue = false;         // NAK verlangt Wiederholung
    uint64_t timerStart = 0;
    int retries = 0;
    bool eofIssued = false;
    bool txDone = false;
    bool stdinEof = false;

    // ---- Empfänger (fremde Richtung) ----
    uint8_t rxExpected = 0;
    bool ackOwed = false;
    bool nakOwed = false;
    bool rxDone = false;
    bool stdoutBroken = false;

    // ---- Ende ----
    bool doneReached = false;
    bool peerDoneSeen = false;
    bool finalPushed = false;     // Rahmen mit DONE-Bit nach peerDoneSeen abgelegt
    bool tailActive = false;
    uint64_t tailStart = 0;
    uint64_t lingerStart = 0;
    uint64_t lastDoneAck = 0;
    bool finished = false;
    int exitCode = EXIT_OK_DONE;

    bool seenPeer = false;
    Clock::time_point lastWaitMsg;
    Clock::time_point startTime;
    Stats st;

    Impl(const Config& c, Phy& p)
        : cfg(c), phy(p), parser(clampPay(c.max_payload)), maxPay(clampPay(c.max_payload)) {
        lastWaitMsg = startTime = Clock::now();
    }

    static int clampPay(int v) {
        if (v < 1) return 1;
        if (v > static_cast<int>(FRAME_MAX_PAYLOAD)) return static_cast<int>(FRAME_MAX_PAYLOAD);
        return v;
    }

    bool isDone() const { return txDone && rxDone; }

    void finish(int code) {
        finished = true;
        exitCode = code;
    }

    // ------------------------------------------------------------------ Senden

    // Rahmen vollständig und auf einmal in die TX-Queue legen (5.4). DONE-Bit und ACKNO werden
    // bei jedem Senden frisch gesetzt (huckepack, 6.5).
    bool pushFrame(Frame f) {
        f.done = isDone();
        f.ackno = rxExpected;
        uint8_t buf[FRAME_ENC_MAX];
        const std::size_t n = frameEncode(f, buf);
        if (!phy.txPush(buf, n)) return false;
        ++st.framesSent;
        if (f.done && peerDoneSeen) finalPushed = true;
        return true;
    }

    bool pushControl(uint8_t type) {
        Frame f;
        f.type = type;
        return pushFrame(f);
    }

    // Offenen Rahmen (erstmals oder wiederholt) senden.
    void sendOut() {
        if (pushFrame(out)) {
            pendingFirst = false;
            inFlight = true;
            timerStart = phy.txCharCount();
        } else {
            pendingFirst = true;   // beim nächsten Durchlauf erneut versuchen
            logMsg(LOG_INFO, "TX-Queue voll, Rahmen SEQ=%u wird spaeter gelegt", out.seq);
        }
    }

    void openFrame(uint8_t type, const uint8_t* data, int len) {
        out = Frame();
        out.type = type;
        out.seq = txSeq;
        out.len = static_cast<uint8_t>(len);
        if (len) std::memcpy(out.payload, data, static_cast<std::size_t>(len));
        hasOut = true;
        retries = 0;
        retxDue = false;
        sendOut();
    }

    void retransmit(const char* why) {
        ++retries;
        if (retries > cfg.max_retries) {
            logMsg(LOG_MUST, "FEHLER: %s SEQ=%u: %d Wiederholungen erfolglos (MAX_RETRIES=%d), Abbruch",
                   frameTypeName(out.type), out.seq, retries - 1, cfg.max_retries);
            finish(EXIT_RETRIES);
            return;
        }
        if (why[0] == 'N') ++st.retxNak; else ++st.retxTimeout;
        logMsg(LOG_MUST, "Wiederholung: %s SEQ=%u, Wiederholung %d/%d, Grund: %s",
               frameTypeName(out.type), out.seq, retries, cfg.max_retries, why);
        retxDue = false;
        sendOut();
    }

    // Gültiger ACKNO (aus irgendeinem Rahmen) bzw. NAK, Senderregeln 6.3 Nr. 3/4.
    void onAckno(uint8_t ackno, bool isNak) {
        if (!hasOut) return;
        if (ackno == static_cast<uint8_t>(out.seq + 1)) {
            if (out.type == FT_EOF) {
                txDone = true;
                logMsg(LOG_MUST, "EOF gesendet und bestaetigt (SEQ=%u)", out.seq);
            } else {
                ++st.blocksSent;
                st.bytesSent += out.len;
                logMsg(LOG_DEBUG, "Block SEQ=%u (%u Byte) bestaetigt", out.seq, out.len);
            }
            hasOut = false;
            pendingFirst = false;
            retxDue = false;
            retries = 0;
            ++txSeq;
        } else if (isNak && ackno == out.seq) {
            if (inFlight) {
                // Ein NAK kann den Rahmen, der gerade erst gesendet wird, nicht betreffen.
                logMsg(LOG_DEBUG, "NAK fuer SEQ=%u ignoriert (Rahmen wird gerade gesendet)", ackno);
            } else {
                logMsg(LOG_INFO, "NAK empfangen fuer SEQ=%u", ackno);
                retxDue = true;
            }
        }
    }

    // ------------------------------------------------------------------ Empfangen

    void writeOut(const uint8_t* d, std::size_t n) {
        if (stdoutBroken || n == 0) return;
        if (std::fwrite(d, 1, n, stdout) != n || std::fflush(stdout) != 0) {
            stdoutBroken = true;
            logMsg(LOG_MUST, "FEHLER: Schreiben auf STDOUT fehlgeschlagen (%s), weitere Daten werden verworfen",
                   std::strerror(errno));
        }
    }

    void onValidFrame(const Frame& f) {
        ++st.framesRecv;
        if (!seenPeer) {
            seenPeer = true;
            logMsg(LOG_MUST, "Gegenseite erkannt (erster gueltiger Rahmen: %s)", frameTypeName(f.type));
        }
        if (f.done) peerDoneSeen = true;

        onAckno(f.ackno, f.type == FT_NAK);

        if (f.type != FT_DATA && f.type != FT_EOF) return;   // ACK/NAK nie beantworten

        const bool isEof = (f.type == FT_EOF);
        if (f.seq == rxExpected) {
            if (rxDone) {
                ++st.protoErrors;
                logMsg(LOG_MUST, "Protokollfehler: %s SEQ=%u nach EOF verworfen", frameTypeName(f.type), f.seq);
                return;
            }
            if (isEof) {
                rxDone = true;
                std::fflush(stdout);
                logMsg(LOG_MUST, "EOF empfangen (SEQ=%u)", f.seq);
            } else {
                writeOut(f.payload, f.len);
                ++st.blocksRecv;
                st.bytesRecv += f.len;
                logMsg(LOG_DEBUG, "DATA SEQ=%u (%u Byte) angenommen", f.seq, f.len);
            }
            ++rxExpected;
            ackOwed = true;
        } else if (f.seq == static_cast<uint8_t>(rxExpected - 1)) {
            ++st.duplicates;
            logMsg(LOG_MUST, "Duplikat verworfen: %s SEQ=%u (ACK wird wiederholt)", frameTypeName(f.type), f.seq);
            ackOwed = true;
            if (isEof && doneReached) {
                // Gegenseite hat unser ACK nicht bekommen: Nachlauf neu starten, Ende neu abwarten (7.2 c).
                lingerStart = phy.txCharCount();
                tailActive = false;
                finalPushed = false;
                peerDoneSeen = false;
            }
        } else {
            ++st.protoErrors;
            logMsg(LOG_MUST, "Protokollfehler: %s SEQ=%u, erwartet %u, verworfen", frameTypeName(f.type), f.seq,
                   rxExpected);
            ackOwed = true;
        }
    }

    void onRxByte(uint8_t b) {
        const ParseEvent ev = parser.feed(b);
        handleEvent(ev);
    }

    void handleEvent(ParseEvent ev) {
        switch (ev) {
            case ParseEvent::None:
                break;
            case ParseEvent::Frame:
                onValidFrame(parser.frame());
                break;
            case ParseEvent::BadFrame:
                ++st.badFrames;
                nakOwed = true;
                logMsg(LOG_MUST, "%s: Rahmen (%u Byte) verworfen, NAK wird gesendet", parser.reason(),
                       static_cast<unsigned>(parser.droppedBytes()));
                break;
            case ParseEvent::Dropped:
                ++st.dropped;
                logMsg(LOG_MUST, "Rahmen verworfen: %s (%u Byte)", parser.reason(),
                       static_cast<unsigned>(parser.droppedBytes()));
                break;
        }
    }

    void drainRx() {
        uint16_t e;
        while (phy.rxPop(e)) {
            if (e == RX_SYNC_LOST) {
                ++st.syncLost;
                logMsg(LOG_MUST, "SYNC_LOST: Zeichensynchronisation verloren");
                handleEvent(parser.syncLost());
            } else if (e == RX_SYNC_OK) {
                logMsg(LOG_MUST, "SYNC_OK: Zeichensynchronisation eingerastet");
            } else if (e <= 0xFF) {
                onRxByte(static_cast<uint8_t>(e));
            }
            if (finished) return;
        }
    }

    // ------------------------------------------------------------------ STDIN

    // Liest bis zu maxPay sofort verfügbare Bytes. Rückgabe: >0 Bytes, 0 = nichts da, -1 = EOF.
    int readStdin(uint8_t* buf) {
        struct pollfd pfd;
        pfd.fd = STDIN_FILENO;
        pfd.events = POLLIN;
        pfd.revents = 0;
        const int r = ::poll(&pfd, 1, 0);
        if (r < 0) return (errno == EINTR) ? 0 : -1;
        if (r == 0) return 0;
        if (pfd.revents & POLLNVAL) return -1;
        if (!(pfd.revents & (POLLIN | POLLHUP | POLLERR))) return 0;
        const ssize_t n = ::read(STDIN_FILENO, buf, static_cast<std::size_t>(maxPay));
        if (n > 0) return static_cast<int>(n);
        if (n == 0) return -1;
        if (errno == EINTR || errno == EAGAIN) return 0;
        logMsg(LOG_MUST, "FEHLER beim Lesen von STDIN: %s (behandle als EOF)", std::strerror(errno));
        return -1;
    }

    // ------------------------------------------------------------------ Hauptschritt

    void updateDone() {
        if (!doneReached && isDone()) {
            doneReached = true;
            lingerStart = phy.txCharCount();
            lastDoneAck = lingerStart;
            logMsg(LOG_MUST, "DONE: beide Richtungen vollstaendig uebertragen");
        }
    }

    void checkEnd() {
        if (!doneReached) {
            if (seenPeer && phy.msSinceLastTurn() >= static_cast<uint64_t>(cfg.t_link_dead_ms)) {
                logMsg(LOG_MUST, "FEHLER: Verbindung verloren (seit %d ms kein Takt), Abbruch", cfg.t_link_dead_ms);
                finish(EXIT_LINK_DEAD);
            } else if (!seenPeer && msSince(lastWaitMsg) >= 5000) {
                lastWaitMsg = Clock::now();
                logMsg(LOG_MUST, "warte auf Gegenseite ...");
            }
            return;
        }
        if (finalPushed && !tailActive && phy.txIdle()) {
            tailActive = true;
            tailStart = phy.txCharCount();
        }
        if (tailActive && phy.txCharCount() - tailStart >= static_cast<uint64_t>(cfg.n_tail_fill)) {
            logMsg(LOG_MUST, "Beenden (Grund a): DONE beidseitig bestaetigt, Abschluss gesendet");
            finish(EXIT_OK_DONE);
        } else if (phy.msSinceLastTurn() >= static_cast<uint64_t>(cfg.t_done_stall_ms)) {
            logMsg(LOG_MUST, "Beenden (Grund b): DONE und Leitung steht seit %d ms still", cfg.t_done_stall_ms);
            finish(EXIT_OK_DONE);
        } else if (phy.txCharCount() - lingerStart >= static_cast<uint64_t>(cfg.t_linger_chars)) {
            logMsg(LOG_MUST, "Beenden (Grund c): DONE und %d Zeichen Nachlauf ohne wiederholtes EOF",
                   cfg.t_linger_chars);
            finish(EXIT_OK_DONE);
        }
    }

    void produceTx() {
        if (tailActive) return;            // nach dem Abschlussrahmen nur noch Füllzeichen
        if (!phy.txEmpty()) return;        // nur an Rahmengrenzen (6.5)
        if (nakOwed) {                     // 1. NAK
            if (pushControl(FT_NAK)) {
                ++st.nakSent;
                nakOwed = false;
                ackOwed = false;
                logMsg(LOG_DEBUG, "NAK gesendet (ACKNO=%u)", rxExpected);
            }
            return;
        }
        if (ackOwed) {                     // 2. ACK
            if (pushControl(FT_ACK)) {
                ++st.ackSent;
                ackOwed = false;
                lastDoneAck = phy.txCharCount();
                logMsg(LOG_DEBUG, "ACK gesendet (ACKNO=%u)", rxExpected);
            }
            return;
        }
        if (hasOut) {                      // 3. Wiederholung
            if (pendingFirst) {
                sendOut();
            } else if (!inFlight) {
                if (retxDue) retransmit("NAK");
                else if (phy.txCharCount() - timerStart >= static_cast<uint64_t>(cfg.t_ack_chars))
                    retransmit("Timeout");
            }
            return;
        }
        if (!txDone && !eofIssued) {       // 4. neuer DATA/EOF-Rahmen
            if (!stdinEof) {
                uint8_t buf[FRAME_MAX_PAYLOAD];
                const int n = readStdin(buf);
                if (n > 0) {
                    openFrame(FT_DATA, buf, n);
                    return;
                }
                if (n < 0) {
                    stdinEof = true;
                    logMsg(LOG_INFO, "STDIN beendet (EOF)");
                }
            }
            if (stdinEof) {
                eofIssued = true;
                logMsg(LOG_MUST, "EOF-Rahmen wird gesendet (SEQ=%u)", txSeq);
                openFrame(FT_EOF, nullptr, 0);
                return;
            }
        }
        if (doneReached) {                 // 5. DONE-ACK
            const bool finalDue = peerDoneSeen && !finalPushed;
            if (finalDue || phy.txCharCount() - lastDoneAck >= static_cast<uint64_t>(cfg.t_done_repeat_chars)) {
                if (pushControl(FT_ACK)) {
                    ++st.ackSent;
                    lastDoneAck = phy.txCharCount();
                    logMsg(LOG_DEBUG, "DONE-ACK gesendet");
                }
            }
        }
    }

    void step() {
        if (finished) return;
        if (phy.txEmpty()) inFlight = false;
        drainRx();
        if (finished) return;
        updateDone();
        checkEnd();
        if (finished) return;
        produceTx();
    }
};

// ====================================================================== public

Link::Link(const Config& cfg, Phy& phy) : impl_(new Impl(cfg, phy)) {
    if (!crc16SelfTest()) logMsg(LOG_MUST, "FEHLER: CRC-16-Selbsttest fehlgeschlagen");
    logMsg(LOG_INFO, "Link bereit: max_payload=%d t_ack_chars=%d max_retries=%d", impl_->maxPay, cfg.t_ack_chars,
           cfg.max_retries);
}

Link::~Link() { delete impl_; }

void Link::step() { impl_->step(); }

bool Link::finished() const { return impl_->finished; }

int Link::exitCode() const { return impl_->exitCode; }

void Link::printSummary() const {
    const Stats& s = impl_->st;
    const PhyStats& p = impl_->phy.stats();
    const double sec = static_cast<double>(msSince(impl_->startTime)) / 1000.0;
    logMsg(LOG_MUST,
           "Statistik: gesendet %llu Bloecke/%llu Byte, empfangen %llu Bloecke/%llu Byte, Dauer %.1f s",
           (unsigned long long)s.blocksSent, (unsigned long long)s.bytesSent, (unsigned long long)s.blocksRecv,
           (unsigned long long)s.bytesRecv, sec);
    logMsg(LOG_MUST,
           "Statistik: Wiederholungen %llu (NAK %llu, Timeout %llu), CRC-/Formatfehler %llu, verworfen %llu, "
           "Duplikate %llu, Protokollfehler %llu",
           (unsigned long long)(s.retxNak + s.retxTimeout), (unsigned long long)s.retxNak,
           (unsigned long long)s.retxTimeout, (unsigned long long)s.badFrames, (unsigned long long)s.dropped,
           (unsigned long long)s.duplicates, (unsigned long long)s.protoErrors);
    logMsg(LOG_MUST,
           "Statistik: Rahmen gesendet %llu (ACK %llu, NAK %llu), empfangen %llu, SYNC_LOST %llu, Zeichen gesendet %llu",
           (unsigned long long)s.framesSent, (unsigned long long)s.ackSent, (unsigned long long)s.nakSent,
           (unsigned long long)s.framesRecv, (unsigned long long)s.syncLost, (unsigned long long)p.txChars);
}
