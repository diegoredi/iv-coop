#include "common/types.hpp"
#include "net/transport.hpp"

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <iostream>

namespace {

std::atomic<bool> g_running{true};

void OnSignal(int) {
    g_running.store(false);
}

uint16_t ParsePort(int argc, char* argv[]) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--port") == 0) {
            const int port = std::atoi(argv[i + 1]);
            if (port > 0 && port <= 65535) {
                return static_cast<uint16_t>(port);
            }
        }
    }
    return ivcoop::common::kDefaultPort;
}

} // namespace

int main(int argc, char* argv[]) {
    const uint16_t port = ParsePort(argc, argv);
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

    ivcoop::net::Transport server;
    server.SetPeerEventHandler([](const ivcoop::net::PeerEvent& ev) {
        const char* kind = (ev.type == ivcoop::net::PeerEventType::Connected) ? "connected" : "disconnected";
        std::cout << "[relay] peer " << static_cast<int>(ev.peer_id)
                  << " (" << ev.address << ":" << ev.port << ") " << kind << "\n";
    });
    server.SetPacketHandler([&server](const ivcoop::net::RawPacket& pkt) {
        // Phase 1 relay forwards packets transparently to all other connected peers in the room.
        server.Broadcast(pkt.channel, pkt.bytes, pkt.peer_id);
    });

    if (!server.StartHost(port, ivcoop::common::kMaxPlayers - 1)) {
        std::cerr << "[relay] ERROR: failed to bind ENet UDP port " << port << "\n";
        return 1;
    }

    std::cout << "IV-COOP Relay/Signaling Server v0.1.0-dev listening on UDP port "
              << server.BoundPort() << " (max " << static_cast<int>(ivcoop::common::kMaxPlayers)
              << " players)\n";

    while (g_running.load()) {
        server.Poll(20);
    }

    server.Stop();
    std::cout << "[relay] shutdown complete.\n";
    return 0;
}
