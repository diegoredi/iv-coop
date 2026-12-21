#pragma once

#include "common/protocol/packet_types.hpp"
#include "net/datagram_tunnel.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace ivcoop::net {

namespace detail {
struct TunnelRoute;
}

struct NetworkMetrics {
    uint32_t rtt_ms = 0;
    float packet_loss_pct = 0.0f;
    float tx_kbps = 0.0f;
    float rx_kbps = 0.0f;
    uint8_t connected_peers = 0;
};

struct RawPacket {
    uint8_t peer_id = 0; // On host: 1..3 for clients; on client: 0 for host
    common::protocol::NetChannel channel = common::protocol::NetChannel::ReliableOrdered;
    std::vector<uint8_t> bytes;
    uint64_t connection_id = 0;
};

enum class PeerEventType : uint8_t {
    Connected = 0,
    Disconnected = 1
};

struct PeerEvent {
    PeerEventType type = PeerEventType::Connected;
    uint8_t peer_id = 0;
    std::string address;
    uint16_t port = 0;
    uint64_t connection_id = 0;
};

enum class RelayStatus : uint8_t {
    Disabled = 0,    // Hosting directly (players need to reach the host's UDP port).
    Registering = 1, // Waiting for the relay to assign a public session port.
    Ready = 2,       // Invite should point to relay_ipv4:public_port.
    Unreachable = 3  // No answer (or an error) from the relay; still retrying in the background.
};

struct RelayInfo {
    RelayStatus status = RelayStatus::Disabled;
    std::array<uint8_t, 4> relay_ipv4{};
    uint16_t public_port = 0;
};

// Real ENet UDP transport (4 channels, peer slot management, thread-safe send queue).
class Transport {
public:
    using PacketHandler = std::function<void(const RawPacket&)>;
    using PeerEventHandler = std::function<void(const PeerEvent&)>;
    static constexpr uint8_t kPeerSlotCount = 8;

    Transport();
    ~Transport();

    Transport(const Transport&) = delete;
    Transport& operator=(const Transport&) = delete;

    bool StartHost(uint16_t port, uint8_t max_peers = 3);
    // relay_join_token != 0: also ask an IV-COOP relay at host:port to admit us to that
    // session (harmless when host:port is a game host reached directly).
    bool Connect(const std::string& host, uint16_t port, uint32_t relay_join_token = 0);
    void Stop();

    // Host only, after StartHost(): register this session with the IV-COOP single-port UDP
    // relay (src/server/ivcoop_relay.py) so players can join through it without any port
    // forwarding or firewall rule. Relayed clients appear to ENet as virtual peers
    // 240.0.<cid>:1; their traffic is (un)wrapped by the ENet intercept and send hooks.
    bool StartRelayHosting(const std::string& relay_host, uint16_t control_port, uint32_t token);
    RelayInfo GetRelayInfo() const;

    // Tunnel peers (e.g. Steam P2P): the tunnel carries ENet's datagrams for peers that appear to ENet as virtual
    // addresses 241.0.<slot>:1. Host: after StartHost(), any admitted tunnel peer can connect. Client: connect to
    // the tunnel peer `host_key` instead of an address. The tunnel must outlive the session (Stop() lets go of it).
    bool AttachTunnel(DatagramTunnel* tunnel);
    bool ConnectThroughTunnel(DatagramTunnel* tunnel, uint64_t host_key);
    bool UsesTunnel() const;
    // Internal: called from the ENet intercept hook (poll thread, mutex_ held). 1 = consumed, 0 = ENet goes on.
    int HandleInterceptLocked(void* enet_host);
    // Internal: called from the ENet intercept hook (poll thread, mutex_ held).
    // Returns ENet intercept semantics: 1 = consumed, 0 = let ENet process (possibly rewritten).
    int HandleRelayDatagramLocked(void* enet_host);

    // Caller-driven poll (for deterministic tests/server) or driven automatically by StartPollThread().
    void Poll(uint32_t timeout_ms = 0);
    void StartPollThread(uint32_t poll_timeout_ms = 5);
    void StopPollThread();

    bool Send(uint8_t peer_id, common::protocol::NetChannel channel, const std::vector<uint8_t>& bytes,
              uint64_t connection_id = 0);
    void Broadcast(common::protocol::NetChannel channel, const std::vector<uint8_t>& bytes, uint8_t exclude_peer_id = 255);
    void DisconnectPeer(uint8_t peer_id, bool immediate = false, uint64_t connection_id = 0);

    void SetPacketHandler(PacketHandler handler);
    void SetPeerEventHandler(PeerEventHandler handler);

    bool IsRunning() const noexcept { return running_.load(); }
    bool IsHost() const noexcept { return is_host_.load(); }
    bool IsConnectedToHost() const noexcept { return connected_to_host_.load(); }
    uint16_t BoundPort() const noexcept { return bound_port_.load(); }
    uint32_t GetPeerRttMs(uint8_t peer_id) const;
    NetworkMetrics GetMetrics() const;

private:
    struct PendingSend {
        uint8_t target_peer_id = 0;
        uint8_t exclude_peer_id = 255;
        bool broadcast = false;
        common::protocol::NetChannel channel = common::protocol::NetChannel::ReliableOrdered;
        std::vector<uint8_t> bytes;
        uint64_t connection_id = 0;
    };

    enum class RelayRole : uint8_t { None, Host, Client };
    struct RelayState {
        RelayRole role = RelayRole::None;
        RelayStatus status = RelayStatus::Disabled;
        uint32_t host = 0;           // ENet address host (network byte order)
        uint16_t control_port = 0;
        uint32_t token = 0;
        uint16_t public_port = 0;
        uint64_t started_ms = 0;
        uint64_t next_register_ms = 0;
        uint64_t last_ack_ms = 0;
        bool joined = false;        // client: relay admitted us
        bool error_logged = false;
    };

    void RelayTickLocked(uint64_t now_ms);
    void PumpTunnelLocked();
    int HandleTunnelDatagramLocked(void* enet_host);
    std::shared_ptr<detail::TunnelRoute> tunnel_;
    void SendRelayLocked(uint8_t type, const std::vector<uint8_t>& body);

    void FlushPendingSendsLocked();
    void UpdateMetricsLocked(uint64_t now_ms);
    uint8_t AllocatePeerSlotLocked(void* enet_peer);
    void ReleasePeerSlotLocked(uint8_t peer_id);

    mutable std::mutex mutex_;
    mutable std::mutex callback_mutex_;
    std::mutex send_mutex_;

    void* host_ = nullptr;                                   // ENetHost*
    std::array<void*, kPeerSlotCount> peers_{};               // ENetPeer* indexed by peer_id
    std::array<uint64_t, kPeerSlotCount> peer_connections_{};
    uint64_t next_connection_id_ = 0;
    std::array<uint32_t, kPeerSlotCount> peer_rtt_ms_{};
    std::queue<PendingSend> pending_sends_;

    std::atomic<bool> running_{false};
    std::atomic<bool> is_host_{false};
    std::atomic<bool> connected_to_host_{false};
    std::atomic<uint16_t> bound_port_{0};
    uint8_t max_peers_ = 3;
    RelayState relay_{};

    uint64_t metrics_window_start_ms_ = 0;
    uint64_t tx_bytes_window_ = 0;
    uint64_t rx_bytes_window_ = 0;
    NetworkMetrics metrics_{};

    PacketHandler handler_;
    PeerEventHandler peer_handler_;

    std::atomic<bool> thread_running_{false};
    std::thread poll_thread_;
};

} // namespace ivcoop::net
