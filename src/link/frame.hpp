// frame.hpp – Rahmenaufbau, Byte-Stuffing und Rahmenparser (PROTOCOL.md 5.1, 5.2).
// Eigentümer: link-arq. Reine Logik, kein I/O.
#pragma once
#include <cstddef>
#include <cstdint>

constexpr uint8_t FRAME_FLAG = 0x7E;
constexpr uint8_t FRAME_ESC  = 0x7D;
constexpr uint8_t FRAME_XOR  = 0x20;

enum FrameType : uint8_t {
    FT_DATA = 0x1,
    FT_EOF  = 0x2,
    FT_ACK  = 0x3,
    FT_NAK  = 0x4,
};
constexpr uint8_t FRAME_DONE_BIT = 0x80;

constexpr std::size_t FRAME_MAX_PAYLOAD = 255;                       // LEN passt in 1 Byte
constexpr std::size_t FRAME_RAW_MAX = 4 + FRAME_MAX_PAYLOAD + 2;     // ungestopft, 261
constexpr std::size_t FRAME_ENC_MAX = 2 * FRAME_RAW_MAX + 2;         // gestopft + 2 Flags, 524

struct Frame {
    uint8_t type = 0;      // FrameType (Bits 0-3)
    bool done = false;     // DONE-Bit (Bit 7 von TYPE)
    uint8_t seq = 0;
    uint8_t ackno = 0;
    uint8_t len = 0;
    uint8_t payload[FRAME_MAX_PAYLOAD] = {0};
};

// Baut FLAG | gestopfter Rahmen | FLAG nach out (mind. FRAME_ENC_MAX Byte). Liefert die Länge.
std::size_t frameEncode(const Frame& f, uint8_t* out);

const char* frameTypeName(uint8_t type);

enum class ParseEvent {
    None,      // nichts Neues
    Frame,     // gültiger Rahmen in frame()
    BadFrame,  // CRC-/Formatfehler bei >= 6 Byte -> NAK (6.4); Grund in reason()
    Dropped,   // verworfen ohne NAK (kurzer Puffer, 7D 7E, SYNC_LOST); Grund in reason()
};

class FrameParser {
public:
    explicit FrameParser(int maxPayload) : maxPayload_(maxPayload) {}

    // Ein empfangenes Byte verarbeiten.
    ParseEvent feed(uint8_t b);
    // SYNC_LOST: Puffer verwerfen. Dropped, wenn Bytes verworfen wurden, sonst None.
    ParseEvent syncLost();

    const Frame& frame() const { return frame_; }       // gültig nach ParseEvent::Frame
    const char* reason() const { return reason_; }      // gültig nach BadFrame/Dropped
    std::size_t droppedBytes() const { return dropped_; }

private:
    ParseEvent endOfBuffer();

    int maxPayload_;
    uint8_t buf_[FRAME_RAW_MAX];
    std::size_t n_ = 0;
    bool esc_ = false;
    bool overflow_ = false;
    Frame frame_;
    const char* reason_ = "";
    std::size_t dropped_ = 0;
};
