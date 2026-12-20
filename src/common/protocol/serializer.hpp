#pragma once

#include "common/protocol/packet_types.hpp"
#include "common/types.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ivcoop::common::protocol {

class ByteWriter {
public:
    void WriteBool(bool v);
    void WriteI8(int8_t v);
    void WriteU8(uint8_t v);
    void WriteU16(uint16_t v);
    void WriteU32(uint32_t v);
    void WriteU64(uint64_t v);
    void WriteF32(float v);
    void WriteVec3(const Vec3& v);
    void WriteQuat(const Quat& q);
    void WriteColor(const PlayerColor& c);
    void WriteString(const std::string& s);
    void WriteHeader(PacketType type, uint32_t payload_size, uint16_t protocol_version = kProtocolVersion);

    const std::vector<uint8_t>& Data() const noexcept { return buf_; }
    std::vector<uint8_t> Take() noexcept { return std::move(buf_); }

private:
    std::vector<uint8_t> buf_;
};

class ByteReader {
public:
    ByteReader(const uint8_t* data, size_t size) noexcept : data_(data), size_(size) {}

    bool ReadBool(bool& out) noexcept;
    bool ReadI8(int8_t& out) noexcept;
    bool ReadU8(uint8_t& out) noexcept;
    bool ReadU16(uint16_t& out) noexcept;
    bool ReadU32(uint32_t& out) noexcept;
    bool ReadU64(uint64_t& out) noexcept;
    bool ReadF32(float& out) noexcept;
    bool ReadVec3(Vec3& out) noexcept;
    bool ReadQuat(Quat& out) noexcept;
    bool ReadColor(PlayerColor& out) noexcept;
    bool ReadString(std::string& out, uint16_t max_len = 512);
    bool ReadHeader(PacketHeader& out) noexcept;

    size_t Remaining() const noexcept { return size_ - offset_; }
    size_t Offset() const noexcept { return offset_; }

private:
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
    size_t offset_ = 0;
};

} // namespace ivcoop::common::protocol
