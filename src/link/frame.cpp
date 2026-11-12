// frame.cpp – siehe frame.hpp.
#include "frame.hpp"

#include <cstring>

#include "crc16.hpp"

static std::size_t putStuffed(uint8_t* out, std::size_t pos, uint8_t b) {
    if (b == FRAME_FLAG || b == FRAME_ESC) {
        out[pos++] = FRAME_ESC;
        out[pos++] = static_cast<uint8_t>(b ^ FRAME_XOR);
    } else {
        out[pos++] = b;
    }
    return pos;
}

std::size_t frameEncode(const Frame& f, uint8_t* out) {
    uint8_t raw[FRAME_RAW_MAX];
    std::size_t n = 0;
    raw[n++] = static_cast<uint8_t>((f.type & 0x0F) | (f.done ? FRAME_DONE_BIT : 0));
    raw[n++] = f.seq;
    raw[n++] = f.ackno;
    raw[n++] = f.len;
    if (f.len) std::memcpy(raw + n, f.payload, f.len);
    n += f.len;
    const uint16_t crc = crc16(raw, n);
    raw[n++] = static_cast<uint8_t>(crc >> 8);   // CRC_HI zuerst
    raw[n++] = static_cast<uint8_t>(crc & 0xFF);

    std::size_t pos = 0;
    out[pos++] = FRAME_FLAG;
    for (std::size_t i = 0; i < n; ++i) pos = putStuffed(out, pos, raw[i]);
    out[pos++] = FRAME_FLAG;
    return pos;
}

const char* frameTypeName(uint8_t type) {
    switch (type & 0x0F) {
        case FT_DATA: return "DATA";
        case FT_EOF:  return "EOF";
        case FT_ACK:  return "ACK";
        case FT_NAK:  return "NAK";
        default:      return "?";
    }
}

ParseEvent FrameParser::syncLost() {
    const std::size_t had = n_;
    n_ = 0;
    esc_ = false;
    overflow_ = false;
    dropped_ = had;
    if (had) {
        reason_ = "SYNC_LOST, angefangener Rahmen verworfen";
        return ParseEvent::Dropped;
    }
    return ParseEvent::None;
}

ParseEvent FrameParser::endOfBuffer() {
    const std::size_t n = n_;
    const bool ovf = overflow_;
    n_ = 0;
    esc_ = false;
    overflow_ = false;
    dropped_ = n;

    if (ovf) {
        reason_ = "Rahmen zu lang (Puffer ueberlaufen)";
        return ParseEvent::BadFrame;
    }
    if (n == 0) return ParseEvent::None;           // mehrere Flags hintereinander / Fuellzeichen
    if (n < 6) {
        reason_ = "Puffer zu kurz fuer einen Rahmen";
        return ParseEvent::Dropped;
    }
    if (crc16(buf_, n) != 0x0000) {
        reason_ = "CRC-Fehler";
        return ParseEvent::BadFrame;
    }
    const uint8_t t = buf_[0];
    const uint8_t type = t & 0x0F;
    const uint8_t len = buf_[3];
    if (t & 0x70) { reason_ = "Formatfehler (reservierte Bits)"; return ParseEvent::BadFrame; }
    if (type < FT_DATA || type > FT_NAK) { reason_ = "Formatfehler (unbekannter Typ)"; return ParseEvent::BadFrame; }
    if (len > maxPayload_) { reason_ = "Formatfehler (LEN zu gross)"; return ParseEvent::BadFrame; }
    if (n != static_cast<std::size_t>(4 + len + 2)) { reason_ = "Formatfehler (Laenge passt nicht zu LEN)"; return ParseEvent::BadFrame; }
    if (type == FT_DATA ? (len < 1) : (len != 0)) { reason_ = "Formatfehler (LEN passt nicht zum Typ)"; return ParseEvent::BadFrame; }

    frame_.type = type;
    frame_.done = (t & FRAME_DONE_BIT) != 0;
    frame_.seq = buf_[1];
    frame_.ackno = buf_[2];
    frame_.len = len;
    if (len) std::memcpy(frame_.payload, buf_ + 4, len);
    return ParseEvent::Frame;
}

ParseEvent FrameParser::feed(uint8_t b) {
    if (b == FRAME_FLAG) {
        if (esc_) {
            // 7D 7E: Abbruch, Puffer verwerfen (5.2). Das Flag beginnt einen neuen Puffer.
            const std::size_t had = n_;
            n_ = 0;
            esc_ = false;
            overflow_ = false;
            dropped_ = had;
            reason_ = "Abbruch (7D 7E), Puffer verworfen";
            return ParseEvent::Dropped;
        }
        return endOfBuffer();
    }
    if (overflow_) return ParseEvent::None;        // bis zum nächsten Flag ignorieren
    if (b == FRAME_ESC) {
        esc_ = true;
        return ParseEvent::None;
    }
    if (esc_) {
        b = static_cast<uint8_t>(b ^ FRAME_XOR);
        esc_ = false;
    }
    if (n_ >= FRAME_RAW_MAX) {
        overflow_ = true;
        return ParseEvent::None;
    }
    buf_[n_++] = b;
    return ParseEvent::None;
}
