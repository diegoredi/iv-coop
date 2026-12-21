#pragma once
// A way for ENet datagrams other than the UDP socket (e.g. Steam's P2P networking): peers are named by a 64-bit
// key (a Steam id). The transport calls it from its poll thread only.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ivcoop::net {

class DatagramTunnel {
public:
    virtual ~DatagramTunnel() = default;
    // One datagram to a peer; false when it could not be handed over (ENet sees a lost datagram).
    virtual bool SendTo(uint64_t key, const uint8_t* data, size_t size) = 0;
    // The next datagram that came in, if any.
    virtual bool ReceiveFrom(uint64_t& key, std::vector<uint8_t>& out) = 0;
    // Host side: may this peer talk to us (e.g. a member of our Steam lobby)?
    virtual bool Admits(uint64_t /*key*/) { return true; }
};

} // namespace ivcoop::net
