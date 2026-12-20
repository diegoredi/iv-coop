#include "common/protocol/serializer.hpp"

#include <cmath>
#include <cstring>

namespace ivcoop::common::protocol {

void ByteWriter::WriteBool(bool v) {
    WriteU8(v ? 1 : 0);
}

void ByteWriter::WriteI8(int8_t v) {
    WriteU8(static_cast<uint8_t>(v));
}

void ByteWriter::WriteU8(uint8_t v) {
    buf_.push_back(v);
}

void ByteWriter::WriteU16(uint16_t v) {
    buf_.push_back(static_cast<uint8_t>(v & 255));
    buf_.push_back(static_cast<uint8_t>((v >> 8) & 255));
}

void ByteWriter::WriteU32(uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        buf_.push_back(static_cast<uint8_t>((v >> (8 * i)) & 255));
    }
}

void ByteWriter::WriteU64(uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        buf_.push_back(static_cast<uint8_t>((v >> (8 * i)) & 255));
    }
}

void ByteWriter::WriteF32(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    WriteU32(bits);
}

void ByteWriter::WriteVec3(const Vec3& v) {
    WriteF32(v.x);
    WriteF32(v.y);
    WriteF32(v.z);
}

void ByteWriter::WriteQuat(const Quat& q) {
    WriteF32(q.x);
    WriteF32(q.y);
    WriteF32(q.z);
    WriteF32(q.w);
}

void ByteWriter::WriteColor(const PlayerColor& c) {
    WriteU8(c.r);
    WriteU8(c.g);
    WriteU8(c.b);
    WriteU8(c.a);
}

void ByteWriter::WriteString(const std::string& s) {
    const uint16_t len = static_cast<uint16_t>(s.size() > 65535 ? 65535 : s.size());
    WriteU16(len);
    buf_.insert(buf_.end(), s.begin(), s.begin() + len);
}

void ByteWriter::WriteHeader(PacketType type, uint32_t payload_size, uint16_t protocol_version) {
    WriteU16(protocol_version);
    WriteU16(static_cast<uint16_t>(type));
    WriteU32(payload_size);
}

bool ByteReader::ReadBool(bool& out) noexcept {
    uint8_t raw = 0;
    if (!ReadU8(raw)) return false;
    out = (raw != 0);
    return true;
}

bool ByteReader::ReadI8(int8_t& out) noexcept {
    uint8_t raw = 0;
    if (!ReadU8(raw)) return false;
    out = static_cast<int8_t>(raw);
    return true;
}

bool ByteReader::ReadU8(uint8_t& out) noexcept {
    if (Remaining() < 1) return false;
    out = data_[offset_++];
    return true;
}

bool ByteReader::ReadU16(uint16_t& out) noexcept {
    if (Remaining() < 2) return false;
    out = static_cast<uint16_t>(data_[offset_]) |
          (static_cast<uint16_t>(data_[offset_ + 1]) << 8);
    offset_ += 2;
    return true;
}

bool ByteReader::ReadU32(uint32_t& out) noexcept {
    if (Remaining() < 4) return false;
    out = 0;
    for (int i = 0; i < 4; ++i) {
        out |= static_cast<uint32_t>(data_[offset_ + i]) << (8 * i);
    }
    offset_ += 4;
    return true;
}

bool ByteReader::ReadU64(uint64_t& out) noexcept {
    if (Remaining() < 8) return false;
    out = 0;
    for (int i = 0; i < 8; ++i) {
        out |= static_cast<uint64_t>(data_[offset_ + i]) << (8 * i);
    }
    offset_ += 8;
    return true;
}

bool ByteReader::ReadF32(float& out) noexcept {
    uint32_t bits = 0;
    if (!ReadU32(bits)) return false;
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    if (!std::isfinite(value)) return false;
    out = value;
    return true;
}

bool ByteReader::ReadVec3(Vec3& out) noexcept {
    return ReadF32(out.x) && ReadF32(out.y) && ReadF32(out.z);
}

bool ByteReader::ReadQuat(Quat& out) noexcept {
    return ReadF32(out.x) && ReadF32(out.y) && ReadF32(out.z) && ReadF32(out.w);
}

bool ByteReader::ReadColor(PlayerColor& out) noexcept {
    return ReadU8(out.r) && ReadU8(out.g) && ReadU8(out.b) && ReadU8(out.a);
}

bool ByteReader::ReadString(std::string& out, uint16_t max_len) {
    uint16_t len = 0;
    if (!ReadU16(len)) return false;
    if (len > max_len || Remaining() < len) return false;
    out.assign(reinterpret_cast<const char*>(data_ + offset_), len);
    offset_ += len;
    return true;
}

bool ByteReader::ReadHeader(PacketHeader& out) noexcept {
    uint16_t version = 0;
    uint16_t raw_type = 0;
    uint32_t payload_size = 0;
    if (!ReadU16(version) || !ReadU16(raw_type) || !ReadU32(payload_size)) {
        return false;
    }
    if (payload_size > kMaxPacketPayloadBytes) {
        return false;
    }
    out.protocol_version = version;
    out.type = static_cast<PacketType>(raw_type);
    out.payload_size = payload_size;
    return true;
}

} // namespace ivcoop::common::protocol
