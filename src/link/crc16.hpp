// crc16.hpp – CRC-16/IBM-3740 (CCITT-FALSE), PROTOCOL.md 5.3.
// Poly 0x1021, Init 0xFFFF, keine Reflexion, XorOut 0. Eigentümer: link-arq.
#pragma once
#include <cstddef>
#include <cstdint>

// CRC über n Bytes. 'crc' erlaubt fortlaufende Berechnung (Start: 0xFFFF).
uint16_t crc16(const uint8_t* data, std::size_t n, uint16_t crc = 0xFFFF);

// Prüft die Testvektoren aus PROTOCOL.md 5.3. true = alle korrekt.
bool crc16SelfTest();
