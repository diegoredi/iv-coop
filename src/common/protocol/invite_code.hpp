#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ivcoop::common::protocol {

struct InviteEndpoint {
    std::array<uint8_t, 4> ipv4 = {127, 0, 0, 1};
    uint16_t port = 7788;
    uint32_t session_token = 0;
};

// Encodes endpoint + session token into Crockford Base32 with CRC-16 checksum.
std::string EncodeInviteCode(const InviteEndpoint& endpoint);
std::optional<InviteEndpoint> DecodeInviteCode(std::string_view code);

} // namespace ivcoop::common::protocol
