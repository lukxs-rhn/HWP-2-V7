// tests/unit_frame.cpp - Unit-Tests fuer CRC-16 und Rahmenformat (PROTOCOL.md 5.1-5.3).
// Baut ohne Hardware: g++ -std=c++17 -Wall -Wextra tests/unit_frame.cpp src/link/crc16.cpp src/link/frame.cpp
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "../src/link/crc16.hpp"
#include "../src/link/frame.hpp"

static int g_checks = 0, g_fail = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(c)) {                                                           \
            ++g_fail;                                                         \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
        }                                                                     \
    } while (0)

typedef std::vector<uint8_t> Bytes;

static Bytes encode(const Frame& f) {
    uint8_t buf[FRAME_ENC_MAX];
    const std::size_t n = frameEncode(f, buf);
    return Bytes(buf, buf + n);
}

// Rohrahmen (ungestopft) mit korrekter CRC: type, seq, ack, len, payload
static Bytes makeRaw(uint8_t type, uint8_t seq, uint8_t ack, uint8_t len, const Bytes& pay) {
    Bytes r = {type, seq, ack, len};
    r.insert(r.end(), pay.begin(), pay.end());
    const uint16_t c = crc16(r.data(), r.size());
    r.push_back(static_cast<uint8_t>(c >> 8));
    r.push_back(static_cast<uint8_t>(c & 0xFF));
    return r;
}

// FLAG | gestopfte Bytes | FLAG
static Bytes toWire(const Bytes& raw) {
    Bytes w = {FRAME_FLAG};
    for (uint8_t b : raw) {
        if (b == FRAME_FLAG || b == FRAME_ESC) {
            w.push_back(FRAME_ESC);
            w.push_back(static_cast<uint8_t>(b ^ FRAME_XOR));
        } else {
            w.push_back(b);
        }
    }
    w.push_back(FRAME_FLAG);
    return w;
}

struct Result {
    std::vector<ParseEvent> events;   // nur Ereignisse != None
    std::vector<Frame> frames;        // gueltige Rahmen
};

static Result feedAll(FrameParser& p, const Bytes& wire) {
    Result r;
    for (uint8_t b : wire) {
        const ParseEvent e = p.feed(b);
        if (e == ParseEvent::None) continue;
        r.events.push_back(e);
        if (e == ParseEvent::Frame) r.frames.push_back(p.frame());
    }
    return r;
}

static Frame makeFrame(uint8_t type, uint8_t seq, uint8_t ack, const Bytes& pay, bool done = false) {
    Frame f;
    f.type = type;
    f.seq = seq;
    f.ackno = ack;
    f.done = done;
    f.len = static_cast<uint8_t>(pay.size());
    if (!pay.empty()) std::memcpy(f.payload, pay.data(), pay.size());
    return f;
}

static bool sameFrame(const Frame& a, const Frame& b) {
    return a.type == b.type && a.done == b.done && a.seq == b.seq && a.ackno == b.ackno && a.len == b.len &&
           std::memcmp(a.payload, b.payload, a.len) == 0;
}

static void testCrc() {
    std::printf("== CRC-16/IBM-3740 (PROTOCOL.md 5.3) ==\n");
    const uint8_t check[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    const uint8_t dataA[] = {0x01, 0x00, 0x00, 0x01, 0x41};
    const uint8_t ack1[] = {0x03, 0x00, 0x01, 0x00};
    const uint8_t eof1[] = {0x02, 0x01, 0x00, 0x00};
    CHECK(crc16(check, sizeof check) == 0x29B1);
    CHECK(crc16(dataA, sizeof dataA) == 0xD089);
    CHECK(crc16(ack1, sizeof ack1) == 0x2C2D);
    CHECK(crc16(eof1, sizeof eof1) == 0x5E98);
    CHECK(crc16(nullptr, 0) == 0xFFFF);   // Init
    CHECK(crc16SelfTest());

    // Restwert 0 bei angehaengter CRC (big endian)
    const uint8_t withCrc[] = {0x01, 0x00, 0x00, 0x01, 0x41, 0xD0, 0x89};
    CHECK(crc16(withCrc, sizeof withCrc) == 0x0000);

    // Fortlaufende Berechnung == einmalige
    const uint16_t part = crc16(check, 4);
    CHECK(crc16(check + 4, 5, part) == 0x29B1);

    // Fuehrende Nullbytes veraendern die CRC (Init 0xFFFF)
    const uint8_t z1[] = {0x00}, z2[] = {0x00, 0x00};
    CHECK(crc16(z1, 1) != crc16(z2, 2));

    // Jeder Einzelbitfehler in 70 Byte wird erkannt
    std::mt19937 rng(7);
    Bytes d(70);
    for (auto& b : d) b = static_cast<uint8_t>(rng());
    const uint16_t ref = crc16(d.data(), d.size());
    bool allDetected = true;
    for (std::size_t i = 0; i < d.size() * 8; ++i) {
        Bytes e = d;
        e[i / 8] ^= static_cast<uint8_t>(1u << (i % 8));
        if (crc16(e.data(), e.size()) == ref) allDetected = false;
    }
    CHECK(allDetected);
}

static void testEncodeVectors() {
    std::printf("== Rahmenformat: feste Vektoren (5.1, 5.3, 9.3) ==\n");
    // DATA, SEQ 0, ACKNO 0, 'A' -> 7E 01 00 00 01 41 D0 89 7E
    Bytes e = encode(makeFrame(FT_DATA, 0, 0, {0x41}));
    const Bytes expect = {0x7E, 0x01, 0x00, 0x00, 0x01, 0x41, 0xD0, 0x89, 0x7E};
    CHECK(e == expect);

    // ACK mit ACKNO 1 -> CRC 2C2D
    Frame ack = makeFrame(FT_ACK, 0, 1, {});
    const Bytes expAck = {0x7E, 0x03, 0x00, 0x01, 0x00, 0x2C, 0x2D, 0x7E};
    CHECK(encode(ack) == expAck);

    // EOF mit SEQ 1 -> CRC 5E98
    const Bytes expEof = {0x7E, 0x02, 0x01, 0x00, 0x00, 0x5E, 0x98, 0x7E};
    CHECK(encode(makeFrame(FT_EOF, 1, 0, {})) == expEof);

    // DONE-Bit = Bit 7 von TYPE, CRC deckt es ab
    Bytes d = encode(makeFrame(FT_ACK, 0, 1, {}, true));
    CHECK(d.size() >= 8 && d[1] == 0x83);
    FrameParser p(64);
    Result r = feedAll(p, d);
    CHECK(r.frames.size() == 1 && r.frames[0].done && r.frames[0].type == FT_ACK);

    CHECK(std::strcmp(frameTypeName(FT_DATA), "DATA") == 0);
    CHECK(std::strcmp(frameTypeName(FT_EOF), "EOF") == 0);
    CHECK(std::strcmp(frameTypeName(FT_ACK), "ACK") == 0);
    CHECK(std::strcmp(frameTypeName(FT_NAK), "NAK") == 0);
}

static void testStuffing() {
    std::printf("== Byte-Stuffing (5.2) ==\n");
    const Bytes pay = {0x7E, 0x7D, 0x00, 0x5E, 0x5D, 0x7E, 0x7E, 0x7D, 0x7D};
    Frame f = makeFrame(FT_DATA, 0x7E, 0x7D, pay);   // auch SEQ/ACKNO muessen gestopft werden
    Bytes w = encode(f);
    CHECK(w.front() == FRAME_FLAG && w.back() == FRAME_FLAG);
    // Im Inneren darf kein rohes 0x7E stehen
    bool innerFlag = false;
    for (std::size_t i = 1; i + 1 < w.size(); ++i) innerFlag |= (w[i] == FRAME_FLAG);
    CHECK(!innerFlag);
    // 0x7E -> 7D 5E, 0x7D -> 7D 5D
    const Bytes seq1 = {0x7D, 0x5E};
    CHECK(w.size() > 4 && Bytes(w.begin() + 2, w.begin() + 4) == seq1);   // TYPE=01, dann SEQ=7E -> 7D 5E
    FrameParser p(64);
    Result r = feedAll(p, w);
    CHECK(r.frames.size() == 1 && r.events.size() == 1 && sameFrame(r.frames[0], f));

    // Schlimmster Fall: 255 Byte lauter 0x7E -> passt in FRAME_ENC_MAX
    Bytes big(255, 0x7E);
    Bytes wb = encode(makeFrame(FT_DATA, 0x7E, 0x7E, big));
    CHECK(wb.size() <= FRAME_ENC_MAX);
    FrameParser pbig(255);
    Result rb = feedAll(pbig, wb);
    CHECK(rb.frames.size() == 1 && rb.frames[0].len == 255 && rb.frames[0].payload[254] == 0x7E);
}

static void testRoundTrip() {
    std::printf("== Rundlauf Encode -> Parser, alle Laengen ==\n");
    std::mt19937 rng(42);
    bool ok = true;
    for (int len = 0; len <= 64; ++len) {
        Bytes pay(static_cast<std::size_t>(len));
        for (auto& b : pay) b = static_cast<uint8_t>(rng());
        const uint8_t types[] = {FT_DATA, FT_EOF, FT_ACK, FT_NAK};
        for (uint8_t t : types) {
            if (t == FT_DATA && len == 0) continue;
            if (t != FT_DATA && len != 0) continue;
            Frame f = makeFrame(t, static_cast<uint8_t>(rng()), static_cast<uint8_t>(rng()), pay, (rng() & 1) != 0);
            FrameParser p(64);
            Bytes w = encode(f);
            // Byte fuer Byte: vor dem letzten Flag darf nichts gemeldet werden
            bool early = false;
            for (std::size_t i = 0; i + 1 < w.size(); ++i) early |= (p.feed(w[i]) != ParseEvent::None);
            const ParseEvent last = p.feed(w.back());
            if (early || last != ParseEvent::Frame || !sameFrame(p.frame(), f)) ok = false;
        }
    }
    CHECK(ok);

    // SEQ/ACKNO-Grenzwerte
    FrameParser p(64);
    Result r = feedAll(p, encode(makeFrame(FT_DATA, 255, 0, {1})));
    CHECK(r.frames.size() == 1 && r.frames[0].seq == 255 && r.frames[0].ackno == 0);
    r = feedAll(p, encode(makeFrame(FT_ACK, 0, 255, {})));
    CHECK(r.frames.size() == 1 && r.frames[0].ackno == 255);

    // Zwei Rahmen mit einem gemeinsamen Flag dazwischen, dazu Fuellzeichen
    Frame f1 = makeFrame(FT_DATA, 1, 0, {'a', 'b'}), f2 = makeFrame(FT_DATA, 2, 0, {'c'});
    Bytes w = {FRAME_FLAG, FRAME_FLAG, FRAME_FLAG};
    Bytes e1 = encode(f1), e2 = encode(f2);
    w.insert(w.end(), e1.begin(), e1.end());
    w.insert(w.end(), e2.begin() + 1, e2.end());   // Flag am Ende von f1 = Anfang von f2
    w.insert(w.end(), {FRAME_FLAG, FRAME_FLAG});
    FrameParser p2(64);
    Result r2 = feedAll(p2, w);
    CHECK(r2.frames.size() == 2 && r2.events.size() == 2 && sameFrame(r2.frames[0], f1) &&
          sameFrame(r2.frames[1], f2));

    // Nur Flags: nie ein Ereignis
    FrameParser p3(64);
    Result r3 = feedAll(p3, Bytes(50, FRAME_FLAG));
    CHECK(r3.events.empty());
}

static void testErrors() {
    std::printf("== Fehlerfaelle (5.1, 5.2, 6.4) ==\n");
    // 1. Jeder Einzelbitfehler im Rohrahmen -> genau ein BadFrame, nie ein Frame
    {
        Bytes pay(10);
        for (std::size_t i = 0; i < pay.size(); ++i) pay[i] = static_cast<uint8_t>(0x70 + i);
        Bytes raw = makeRaw(FT_DATA, 3, 4, 10, pay);
        bool ok = true;
        for (std::size_t bit = 0; bit < raw.size() * 8; ++bit) {
            Bytes bad = raw;
            bad[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
            FrameParser p(64);
            Result r = feedAll(p, toWire(bad));
            if (!(r.events.size() == 1 && r.events[0] == ParseEvent::BadFrame)) ok = false;
        }
        CHECK(ok);
    }
    // 2. Puffer kuerzer als 6 Byte -> Dropped (kein NAK)
    {
        FrameParser p(64);
        Result r = feedAll(p, toWire(Bytes{1, 2, 3, 4, 5}));
        CHECK(r.events.size() == 1 && r.events[0] == ParseEvent::Dropped);
    }
    // 3. Formatfehler bei gueltiger CRC -> BadFrame
    struct Case { const char* name; Bytes raw; };
    std::vector<Case> cases = {
        {"reservierte Bits", makeRaw(0x11, 0, 0, 1, {0x41})},
        {"reservierte Bits 0x40", makeRaw(0x41, 0, 0, 1, {0x41})},
        {"Typ 0", makeRaw(0x00, 0, 0, 0, {})},
        {"Typ 5", makeRaw(0x05, 0, 0, 0, {})},
        {"Typ 15", makeRaw(0x0F, 0, 0, 0, {})},
        {"LEN groesser als Daten", makeRaw(FT_DATA, 0, 0, 3, {0x41})},
        {"LEN kleiner als Daten", makeRaw(FT_DATA, 0, 0, 1, {0x41, 0x42})},
        {"DATA mit LEN 0", makeRaw(FT_DATA, 0, 0, 0, {})},
        {"ACK mit Nutzdaten", makeRaw(FT_ACK, 0, 0, 1, {0x41})},
        {"EOF mit Nutzdaten", makeRaw(FT_EOF, 0, 0, 1, {0x41})},
        {"NAK mit Nutzdaten", makeRaw(FT_NAK, 0, 0, 2, {1, 2})},
    };
    for (const auto& c : cases) {
        FrameParser p(64);
        Result r = feedAll(p, toWire(c.raw));
        const bool ok = r.events.size() == 1 && r.events[0] == ParseEvent::BadFrame;
        if (!ok) std::printf("  Fall: %s\n", c.name);
        CHECK(ok);
    }
    // 4. LEN > maxPayload des Parsers
    {
        FrameParser p(10);
        Result r = feedAll(p, toWire(makeRaw(FT_DATA, 0, 0, 11, Bytes(11, 0x55))));
        CHECK(r.events.size() == 1 && r.events[0] == ParseEvent::BadFrame);
        FrameParser p2(10);
        Result r2 = feedAll(p2, toWire(makeRaw(FT_DATA, 0, 0, 10, Bytes(10, 0x55))));
        CHECK(r2.frames.size() == 1);
    }
    // 5. Abbruch 7D 7E -> Dropped, danach Weiterlesen am naechsten Rahmen
    {
        FrameParser p(64);
        Bytes w = {FRAME_FLAG, 0x01, 0x02, FRAME_ESC, FRAME_FLAG};
        Frame f = makeFrame(FT_DATA, 9, 0, {0x42});
        Bytes e = encode(f);
        w.insert(w.end(), e.begin() + 1, e.end());   // das Flag nach 7D beginnt den neuen Puffer
        Result r = feedAll(p, w);
        CHECK(r.events.size() == 2 && r.events[0] == ParseEvent::Dropped && r.events[1] == ParseEvent::Frame &&
              sameFrame(r.frames[0], f));
    }
    // 6. SYNC_LOST mitten im Rahmen -> verworfen, naechster Rahmen kommt durch
    {
        FrameParser p(64);
        Frame f = makeFrame(FT_DATA, 1, 0, Bytes(20, 0x33));
        Bytes e = encode(f);
        for (std::size_t i = 0; i < 10; ++i) p.feed(e[i]);
        CHECK(p.syncLost() == ParseEvent::Dropped);
        CHECK(p.syncLost() == ParseEvent::None);   // zweites Mal nichts mehr zu verwerfen
        // Rest des alten Rahmens + Flag: darf hoechstens verworfen werden, nie als Frame gelten
        bool bogus = false;
        for (std::size_t i = 10; i < e.size(); ++i) bogus |= (p.feed(e[i]) == ParseEvent::Frame);
        CHECK(!bogus);
        Frame g = makeFrame(FT_DATA, 2, 0, {0x77});
        Result r = feedAll(p, encode(g));
        CHECK(r.frames.size() == 1 && sameFrame(r.frames[0], g));
    }
    // 7. Ueberlauf: zu langer Puffer -> BadFrame am naechsten Flag, danach OK
    {
        FrameParser p(64);
        Bytes w = {FRAME_FLAG};
        w.insert(w.end(), 400, 0x55);
        w.push_back(FRAME_FLAG);
        Result r = feedAll(p, w);
        CHECK(r.events.size() == 1 && r.events[0] == ParseEvent::BadFrame);
        Frame g = makeFrame(FT_DATA, 5, 0, {0x01});
        const Bytes eg = encode(g);
        Result r2 = feedAll(p, Bytes(eg.begin() + 1, eg.end()));
        CHECK(r2.frames.size() == 1 && sameFrame(r2.frames[0], g));
    }
    // 8. Ein gefaelschtes Flag mitten im Rahmen (Bitfehler 7x -> 7E): zwei kaputte Stuecke, nie ein gueltiger Rahmen
    {
        Frame f = makeFrame(FT_DATA, 4, 0, Bytes(12, 0x20));
        Bytes e = encode(f);
        e[6] = FRAME_FLAG;
        FrameParser p(64);
        Result r = feedAll(p, e);
        CHECK(r.frames.empty());
    }
}

int main() {
    testCrc();
    testEncodeVectors();
    testStuffing();
    testRoundTrip();
    testErrors();
    std::printf("unit_frame: %d Pruefungen, %d fehlgeschlagen\n", g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}
