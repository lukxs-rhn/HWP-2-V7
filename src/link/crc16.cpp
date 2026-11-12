// crc16.cpp – siehe crc16.hpp. Tabellengesteuert (256 Einträge, MSB zuerst).
#include "crc16.hpp"

namespace {
struct Table {
    uint16_t t[256];
    Table() {
        for (int i = 0; i < 256; ++i) {
            uint16_t c = static_cast<uint16_t>(i << 8);
            for (int b = 0; b < 8; ++b)
                c = (c & 0x8000) ? static_cast<uint16_t>((c << 1) ^ 0x1021)
                                 : static_cast<uint16_t>(c << 1);
            t[i] = c;
        }
    }
};
const Table& table() {
    static const Table tab;   // einmalig beim ersten Aufruf berechnet
    return tab;
}
}  // namespace

uint16_t crc16(const uint8_t* data, std::size_t n, uint16_t crc) {
    const Table& tab = table();
    for (std::size_t i = 0; i < n; ++i)
        crc = static_cast<uint16_t>((crc << 8) ^ tab.t[((crc >> 8) ^ data[i]) & 0xFF]);
    return crc;
}

bool crc16SelfTest() {
    const uint8_t check[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    const uint8_t dataA[] = {0x01, 0x00, 0x00, 0x01, 0x41};
    const uint8_t ack[]   = {0x03, 0x00, 0x01, 0x00};
    const uint8_t eof[]   = {0x02, 0x01, 0x00, 0x00};
    bool ok = crc16(check, sizeof check) == 0x29B1;
    ok = ok && crc16(dataA, sizeof dataA) == 0xD089;
    ok = ok && crc16(ack, sizeof ack) == 0x2C2D;
    ok = ok && crc16(eof, sizeof eof) == 0x5E98;
    // Restwert: Daten plus angehängte CRC (big endian) -> 0
    const uint8_t withCrc[] = {0x01, 0x00, 0x00, 0x01, 0x41, 0xD0, 0x89};
    ok = ok && crc16(withCrc, sizeof withCrc) == 0x0000;
    return ok;
}
