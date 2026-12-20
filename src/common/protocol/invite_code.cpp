#include "common/protocol/invite_code.hpp"

#include <array>
#include <cctype>
#include <vector>

namespace ivcoop::common::protocol {
namespace {

constexpr std::string_view kAlphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

uint16_t Crc16Ccitt(const uint8_t* data, size_t len) noexcept {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int b = 0; b < 8; ++b) {
            if (crc & 0x8000) {
                crc = static_cast<uint16_t>((crc << 1) ^ 0x1021);
            } else {
                crc <<= 1;
            }
        }
    }
    return crc;
}

int DecodeChar(char c) noexcept {
    const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (up == 'O') return 0;
    if (up == 'I' || up == 'L') return 1;
    const size_t pos = kAlphabet.find(up);
    return pos == std::string_view::npos ? -1 : static_cast<int>(pos);
}

} // namespace

std::string EncodeInviteCode(const InviteEndpoint& ep) {
    // 12 bytes: 4B IPv4 + 2B port + 4B token + 2B CRC16 -> 20 Base32 chars
    std::array<uint8_t, 12> raw{};
    for (size_t i = 0; i < 4; ++i) raw[i] = ep.ipv4[i];
    raw[4] = static_cast<uint8_t>((ep.port >> 8) & 0xFF);
    raw[5] = static_cast<uint8_t>(ep.port & 0xFF);
    raw[6] = static_cast<uint8_t>((ep.session_token >> 24) & 0xFF);
    raw[7] = static_cast<uint8_t>((ep.session_token >> 16) & 0xFF);
    raw[8] = static_cast<uint8_t>((ep.session_token >> 8) & 0xFF);
    raw[9] = static_cast<uint8_t>(ep.session_token & 0xFF);

    const uint16_t crc = Crc16Ccitt(raw.data(), 10);
    raw[10] = static_cast<uint8_t>((crc >> 8) & 0xFF);
    raw[11] = static_cast<uint8_t>(crc & 0xFF);

    std::string out;
    out.reserve(23);
    int bits = 0;
    uint32_t acc = 0;
    size_t emitted = 0;
    for (uint8_t byte : raw) {
        acc = (acc << 8) | byte;
        bits += 8;
        while (bits >= 5) {
            bits -= 5;
            if (emitted > 0 && emitted % 5 == 0) out.push_back('-');
            out.push_back(kAlphabet[(acc >> bits) & 0x1F]);
            ++emitted;
        }
    }
    if (bits > 0) {
        if (emitted > 0 && emitted % 5 == 0) out.push_back('-');
        out.push_back(kAlphabet[(acc << (5 - bits)) & 0x1F]);
    }
    return out;
}

std::optional<InviteEndpoint> DecodeInviteCode(std::string_view code) {
    std::vector<uint8_t> out;
    out.reserve(12);
    int bits = 0;
    uint32_t acc = 0;
    for (char c : code) {
        if (c == '-' || c == ' ') continue;
        const int val = DecodeChar(c);
        if (val < 0) return std::nullopt;
        acc = (acc << 5) | static_cast<uint32_t>(val);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((acc >> bits) & 0xFF));
        }
    }
    if (out.size() != 12) return std::nullopt;
    const uint16_t expected_crc = Crc16Ccitt(out.data(), 10);
    const uint16_t actual_crc = (static_cast<uint16_t>(out[10]) << 8) | out[11];
    if (expected_crc != actual_crc) return std::nullopt;

    InviteEndpoint ep;
    for (size_t i = 0; i < 4; ++i) ep.ipv4[i] = out[i];
    ep.port = static_cast<uint16_t>((out[4] << 8) | out[5]);
    ep.session_token = (static_cast<uint32_t>(out[6]) << 24) |
                       (static_cast<uint32_t>(out[7]) << 16) |
                       (static_cast<uint32_t>(out[8]) << 8) |
                       static_cast<uint32_t>(out[9]);
    return ep;
}

} // namespace ivcoop::common::protocol
