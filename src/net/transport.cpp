#include "net/transport.hpp"

#include "common/logging/log.hpp"

#include "net/enet_send_hook.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <memory>
#include <random>
#include <variant>

namespace ivcoop::net {
namespace {

constexpr uint8_t kChannelCount = 4;

std::atomic<int> g_enet_ref_count{0};
std::mutex g_enet_init_mutex;

bool AcquireEnet() {
    std::lock_guard<std::mutex> lock(g_enet_init_mutex);
    if (g_enet_ref_count.load() == 0) {
        if (enet_initialize() != 0) {
            return false;
        }
    }
    g_enet_ref_count.fetch_add(1);
    return true;
}

void ReleaseEnet() {
    std::lock_guard<std::mutex> lock(g_enet_init_mutex);
    const int prev = g_enet_ref_count.fetch_sub(1);
    if (prev <= 1) {
        g_enet_ref_count.store(0);
        enet_deinitialize();
    }
}

std::string LastSocketError() {
#ifdef _WIN32
    return "WSA error " + std::to_string(WSAGetLastError());
#else
    return "errno " + std::to_string(errno);
#endif
}

uint64_t NowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

enet_uint32 FlagsForChannel(common::protocol::NetChannel channel) noexcept {
    switch (channel) {
        case common::protocol::NetChannel::ReliableOrdered:
            return ENET_PACKET_FLAG_RELIABLE;
        case common::protocol::NetChannel::ReliableUnordered:
            // ENet guarantees independent per-channel ordering; channel 2 avoids head-of-line blocking on channel 0.
            return ENET_PACKET_FLAG_RELIABLE;
        case common::protocol::NetChannel::UnreliableVoice:
            return ENET_PACKET_FLAG_UNSEQUENCED;
        case common::protocol::NetChannel::UnreliableSequenced:
        default:
            return 0;
    }
}

// Relayed clients appear to ENet as virtual peers 240.0.<cid>:1 (240/4 is reserved and
// never routed). The send hook turns datagrams to these addresses into relay DATA frames.
constexpr uint8_t kVirtualPrefix0 = 240;
constexpr uint8_t kVirtualPrefix1 = 0;
constexpr uint16_t kVirtualPort = 1;

bool IsVirtualPeer(const ENetAddress& addr, uint16_t* cid = nullptr) noexcept {
    uint8_t b[4];
    std::memcpy(b, &addr.host, 4); // network byte order == dotted order
    if (b[0] != kVirtualPrefix0 || b[1] != kVirtualPrefix1) return false;
    if (cid) *cid = static_cast<uint16_t>((b[2] << 8) | b[3]);
    return true;
}

ENetAddress VirtualPeerAddress(uint16_t cid) noexcept {
    const uint8_t b[4] = {kVirtualPrefix0, kVirtualPrefix1, static_cast<uint8_t>(cid >> 8), static_cast<uint8_t>(cid)};
    ENetAddress addr{};
    std::memcpy(&addr.host, b, 4);
    addr.port = kVirtualPort;
    return addr;
}

// Tunnel peers (Steam P2P) appear to ENet as 241.0.<slot>:1. The tunnel's datagrams reach ENet as loopback
// datagrams from the host's own socket, wrapped as "IVTN" + a per-session secret + the peer's key; the intercept
// unwraps them and names the tunnel peer as their sender.
constexpr uint8_t kTunnelPrefix0 = 241;
constexpr uint8_t kTunnelPrefix1 = 0;
constexpr uint8_t kTunnelMagic[4] = {'I', 'V', 'T', 'N'};
constexpr size_t kTunnelSecretSize = 16;
constexpr size_t kTunnelHeaderSize = 4 + kTunnelSecretSize + 8;
constexpr size_t kTunnelMaxSlots = 64;
constexpr size_t kTunnelMaxDatagram = ENET_PROTOCOL_MAXIMUM_MTU - kTunnelHeaderSize;
constexpr uint32_t kTunnelMtu = 1100; // Steam's unreliable P2P packets carry at most 1200 bytes

bool IsTunnelPeer(const ENetAddress& addr, uint16_t* slot = nullptr) noexcept {
    uint8_t b[4];
    std::memcpy(b, &addr.host, 4);
    if (b[0] != kTunnelPrefix0 || b[1] != kTunnelPrefix1 || addr.port != kVirtualPort) return false;
    if (slot) *slot = static_cast<uint16_t>((b[2] << 8) | b[3]);
    return true;
}

ENetAddress TunnelPeerAddress(uint16_t slot) noexcept {
    const uint8_t b[4] = {kTunnelPrefix0, kTunnelPrefix1, static_cast<uint8_t>(slot >> 8), static_cast<uint8_t>(slot)};
    ENetAddress addr{};
    std::memcpy(&addr.host, b, 4);
    addr.port = kVirtualPort;
    return addr;
}

uint32_t LoopbackHost() noexcept {
    const uint8_t b[4] = {127, 0, 0, 1};
    uint32_t host = 0;
    std::memcpy(&host, b, 4);
    return host;
}

std::string FormatEnetAddress(const ENetAddress& addr) {
    uint16_t cid = 0;
    if (IsVirtualPeer(addr, &cid)) return "relay-client-" + std::to_string(cid);
    if (IsTunnelPeer(addr, &cid)) return "steam-peer-" + std::to_string(cid);
    char buf[64]{};
    if (enet_address_get_host_ip(&addr, buf, sizeof(buf)) == 0) {
        return std::string(buf);
    }
    return {};
}

// ---- IV-COOP relay protocol (must match src/server/ivcoop_relay.py) ----
constexpr uint8_t kRelayMagic[4] = {'I', 'V', 'R', 'L'};
constexpr uint8_t kRelayVersion = 2;
constexpr uint8_t kRelayRegister = 1;
constexpr uint8_t kRelayRegistered = 2;
constexpr uint8_t kRelayError = 5;
constexpr uint8_t kRelayJoin = 6;
constexpr uint8_t kRelayJoined = 7;
constexpr uint8_t kRelayData = 8;
constexpr uint8_t kRelayUnregister = 9;
constexpr size_t kRelayHeaderSize = 6;
constexpr size_t kRelayDataHeaderSize = kRelayHeaderSize + 2;
constexpr uint64_t kRelayRetryMs = 1000;
constexpr uint64_t kRelayKeepaliveMs = 5000;
constexpr uint64_t kRelayUnreachableAfterMs = 6000;
constexpr uint64_t kRelayUnreachableRetryMs = 3000;
constexpr uint64_t kRelayLostAfterMs = 20000;
constexpr uint64_t kRelayJoinRetryMs = 500;
constexpr uint64_t kRelayJoinWindowMs = 10000;

// Set while Transport::Poll() runs enet_host_service(), so the C intercept hook can
// reach the owning Transport (ENetHost has no user-data field).
thread_local Transport* t_polling_transport = nullptr;

uint32_t ReadU32(const uint8_t* p) noexcept {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

uint16_t ReadU16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

void AppendU32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v >> 24));
    out.push_back(static_cast<uint8_t>(v >> 16));
    out.push_back(static_cast<uint8_t>(v >> 8));
    out.push_back(static_cast<uint8_t>(v));
}

std::string FormatHost(uint32_t enet_host) {
    ENetAddress addr{};
    addr.host = enet_host;
    return FormatEnetAddress(addr);
}

std::vector<uint8_t> RelayFrame(uint8_t type, size_t reserve = 0) {
    std::vector<uint8_t> frame(kRelayMagic, kRelayMagic + 4);
    frame.reserve(kRelayDataHeaderSize + reserve);
    frame.push_back(kRelayVersion);
    frame.push_back(type);
    return frame;
}

int SendRaw(ENetSocket socket, uint32_t host, uint16_t port, const std::vector<uint8_t>& bytes) {
    ENetAddress address{};
    address.host = host;
    address.port = port;
    ENetBuffer buffer{};
    buffer.data = const_cast<uint8_t*>(bytes.data());
    buffer.dataLength = bytes.size();
    return enet_socket_send_raw(socket, &address, &buffer, 1);
}

// Sockets whose virtual peers are reached through a relay (host side).
struct RelayRoute {
    ENetSocket socket = ENET_SOCKET_NULL;
    uint32_t relay_host = 0;
    uint16_t relay_port = 0;
};
std::mutex g_route_mutex;
std::array<RelayRoute, 8> g_routes{};

void SetRoute(ENetSocket socket, uint32_t relay_host, uint16_t relay_port) {
    std::lock_guard<std::mutex> lock(g_route_mutex);
    for (auto& r : g_routes) {
        if (r.socket == socket || r.socket == ENET_SOCKET_NULL) {
            r = {socket, relay_host, relay_port};
            return;
        }
    }
}

void ClearRoute(ENetSocket socket) {
    std::lock_guard<std::mutex> lock(g_route_mutex);
    for (auto& r : g_routes) {
        if (r.socket == socket) r = {};
    }
}

int RelaySendHook(ENetSocket socket, const ENetAddress* address, const ENetBuffer* buffers,
                             size_t buffer_count, int* result) {
    uint16_t cid = 0;
    if (!IsVirtualPeer(*address, &cid)) return 0;
    RelayRoute route;
    {
        std::lock_guard<std::mutex> lock(g_route_mutex);
        for (const auto& r : g_routes) {
            if (r.socket == socket && socket != ENET_SOCKET_NULL) route = r;
        }
    }
    if (route.socket == ENET_SOCKET_NULL) {
        *result = -1; // Virtual peer without a relay: never hand 240.0.x.x to the OS.
        return 1;
    }
    size_t payload = 0;
    for (size_t i = 0; i < buffer_count; ++i) payload += buffers[i].dataLength;
    std::vector<uint8_t> frame = RelayFrame(kRelayData, payload);
    frame.push_back(static_cast<uint8_t>(cid >> 8));
    frame.push_back(static_cast<uint8_t>(cid));
    for (size_t i = 0; i < buffer_count; ++i) {
        const auto* data = static_cast<const uint8_t*>(buffers[i].data);
        frame.insert(frame.end(), data, data + buffers[i].dataLength);
    }
    const int sent = SendRaw(socket, route.relay_host, route.relay_port, frame);
    *result = sent > static_cast<int>(kRelayDataHeaderSize) ? sent - static_cast<int>(kRelayDataHeaderSize) : sent;
    return 1;
}

} // namespace

namespace detail {
// One session's tunnel: its socket, the peers' keys by slot, and the secret of its loopback frames.
struct TunnelRoute {
    DatagramTunnel* tunnel = nullptr;
    ENetSocket socket = ENET_SOCKET_NULL;
    uint16_t port = 0;
    bool client = false; // a client talks to slot 0 (its host) only
    std::array<uint8_t, kTunnelSecretSize> secret{};
    std::mutex mutex;
    std::vector<uint64_t> keys;

    static constexpr uint16_t kNone = 0xFFFF;
    uint16_t SlotOf(uint64_t key, bool add) {
        std::lock_guard<std::mutex> lock(mutex);
        for (size_t i = 0; i < keys.size(); ++i) {
            if (keys[i] == key) return static_cast<uint16_t>(i);
        }
        if (!add || key == 0 || keys.size() >= kTunnelMaxSlots) return kNone;
        keys.push_back(key);
        return static_cast<uint16_t>(keys.size() - 1);
    }
    uint64_t KeyOf(uint16_t slot) {
        std::lock_guard<std::mutex> lock(mutex);
        return slot < keys.size() ? keys[slot] : 0;
    }
};
} // namespace detail

namespace {
std::mutex g_tunnel_mutex;
std::vector<std::shared_ptr<detail::TunnelRoute>> g_tunnels;

void RegisterTunnel(const std::shared_ptr<detail::TunnelRoute>& route) {
    std::lock_guard<std::mutex> lock(g_tunnel_mutex);
    std::erase_if(g_tunnels, [&](const auto& r) { return r->socket == route->socket; });
    g_tunnels.push_back(route);
}

void UnregisterTunnel(ENetSocket socket) {
    std::lock_guard<std::mutex> lock(g_tunnel_mutex);
    std::erase_if(g_tunnels, [&](const auto& r) { return r->socket == socket; });
}

std::shared_ptr<detail::TunnelRoute> FindTunnel(ENetSocket socket) {
    std::lock_guard<std::mutex> lock(g_tunnel_mutex);
    for (const auto& r : g_tunnels) {
        if (r->socket == socket) return r;
    }
    return nullptr;
}

// ENet's sends: tunnel peers go through their tunnel, relay peers through the relay, the rest to the socket.
int SendHook(ENetSocket socket, const ENetAddress* address, const ENetBuffer* buffers, size_t buffer_count, int* result) {
    uint16_t slot = 0;
    if (!IsTunnelPeer(*address, &slot)) return RelaySendHook(socket, address, buffers, buffer_count, result);
    size_t total = 0;
    for (size_t i = 0; i < buffer_count; ++i) total += buffers[i].dataLength;
    *result = static_cast<int>(total); // a datagram the tunnel loses is a lost datagram, not a socket error
    const auto route = FindTunnel(socket);
    const uint64_t key = route ? route->KeyOf(slot) : 0;
    if (!key) return 1;
    std::vector<uint8_t> datagram;
    datagram.reserve(total);
    for (size_t i = 0; i < buffer_count; ++i) {
        const auto* data = static_cast<const uint8_t*>(buffers[i].data);
        datagram.insert(datagram.end(), data, data + buffers[i].dataLength);
    }
    route->tunnel->SendTo(key, datagram.data(), datagram.size());
    return 1;
}

int ENET_CALLBACK TransportIntercept(ENetHost* host, ENetEvent*) {
    Transport* transport = t_polling_transport;
    return transport ? transport->HandleInterceptLocked(host) : 0;
}

uint8_t PeerIdFromData(const void* data) noexcept {
    return static_cast<uint8_t>(reinterpret_cast<uintptr_t>(data));
}

void* DataFromPeerId(uint8_t peer_id) noexcept {
    return reinterpret_cast<void*>(static_cast<uintptr_t>(peer_id));
}

} // namespace

Transport::Transport() {
    peers_.fill(nullptr);
    peer_rtt_ms_.fill(0);
}

Transport::~Transport() {
    Stop();
}

bool Transport::StartHost(uint16_t port, uint8_t max_peers) {
    Stop();
    if (!AcquireEnet()) {
        common::logging::LogError("ENet initialization failed (Winsock unavailable).");
        return false;
    }

    const uint8_t clamped_peers = std::max<uint8_t>(1, std::min<uint8_t>(max_peers, static_cast<uint8_t>(kPeerSlotCount - 1)));
    ENetAddress address{};
    address.host = ENET_HOST_ANY;
    address.port = port;

    ENetHost* host = enet_host_create(&address, clamped_peers, kChannelCount, 0, 0);
    if (!host) {
        common::logging::LogError("Could not bind UDP port " + std::to_string(port) +
                                  " for hosting (" + LastSocketError() +
                                  "). Another program or a second GTA IV instance may be using it.");
        ReleaseEnet();
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        host_ = host;
        peers_.fill(nullptr);
        peer_connections_ = {};
        peer_rtt_ms_.fill(0);
        max_peers_ = clamped_peers;
        bound_port_.store(host->address.port);
        is_host_.store(true);
        connected_to_host_.store(false);
        running_.store(true);
        metrics_window_start_ms_ = NowMs();
        tx_bytes_window_ = 0;
        rx_bytes_window_ = 0;
        metrics_ = {};
    }
    return true;
}

bool Transport::Connect(const std::string& host_str, uint16_t port, uint32_t relay_join_token) {
    Stop();
    if (!AcquireEnet()) {
        common::logging::LogError("ENet initialization failed (Winsock unavailable).");
        return false;
    }

    ENetHost* client = enet_host_create(nullptr, 1, kChannelCount, 0, 0);
    if (!client) {
        common::logging::LogError("Could not create local UDP socket for joining (" + LastSocketError() + ").");
        ReleaseEnet();
        return false;
    }

    ENetAddress address{};
    if (enet_address_set_host(&address, host_str.c_str()) != 0) {
        common::logging::LogError("Could not resolve host address '" + host_str + "'.");
        enet_host_destroy(client);
        ReleaseEnet();
        return false;
    }
    address.port = port;

    ENetPeer* server_peer = enet_host_connect(client, &address, kChannelCount, 0);
    if (!server_peer) {
        common::logging::LogError("ENet could not start a connection to " + host_str + ":" + std::to_string(port) + ".");
        enet_host_destroy(client);
        ReleaseEnet();
        return false;
    }
    common::logging::LogInfo("UDP connection attempt sent to " + host_str + ":" + std::to_string(port) + ".");
    server_peer->data = DataFromPeerId(0);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        host_ = client;
        peers_.fill(nullptr);
        peer_connections_ = {};
        peers_[0] = server_peer;
        peer_rtt_ms_.fill(0);
        max_peers_ = 1;
        bound_port_.store(0);
        is_host_.store(false);
        connected_to_host_.store(false);
        running_.store(true);
        metrics_window_start_ms_ = NowMs();
        tx_bytes_window_ = 0;
        rx_bytes_window_ = 0;
        metrics_ = {};
        if (relay_join_token != 0) {
            // If the endpoint is an IV-COOP relay, JOIN admits us before ENet's connect
            // datagram is flushed by the first Poll(). Direct hosts ignore it.
            relay_ = {};
            relay_.role = RelayRole::Client;
            relay_.host = address.host;
            relay_.control_port = port;
            relay_.token = relay_join_token;
            relay_.started_ms = NowMs();
            client->intercept = TransportIntercept;
            RelayTickLocked(relay_.started_ms);
        }
    }
    return true;
}

void Transport::Stop() {
    StopPollThread();

    bool had_host = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (host_) {
            ENetHost* h = static_cast<ENetHost*>(host_);
            if (relay_.role == RelayRole::Host) {
                std::vector<uint8_t> body;
                AppendU32(body, relay_.token);
                SendRelayLocked(kRelayUnregister, body); // free the relay session right away
            }
            for (void* p : peers_) {
                if (p) {
                    enet_peer_disconnect_now(static_cast<ENetPeer*>(p), 0);
                }
            }
            enet_host_flush(h);
            ClearRoute(h->socket);
            UnregisterTunnel(h->socket);
            enet_host_destroy(h);
            host_ = nullptr;
            had_host = true;
        }
        peers_.fill(nullptr);
        peer_connections_ = {};
        peer_rtt_ms_.fill(0);
        running_.store(false);
        is_host_.store(false);
        connected_to_host_.store(false);
        bound_port_.store(0);
        metrics_ = {};
        relay_ = {};
        tunnel_.reset();
    }

    {
        std::lock_guard<std::mutex> slock(send_mutex_);
        while (!pending_sends_.empty()) {
            pending_sends_.pop();
        }
    }

    if (had_host) {
        ReleaseEnet();
    }
}

bool Transport::StartRelayHosting(const std::string& relay_host, uint16_t control_port, uint32_t token) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!host_ || !is_host_.load()) return false;
    ENetAddress address{};
    if (enet_address_set_host(&address, relay_host.c_str()) != 0) {
        common::logging::LogError("Relay: could not resolve '" + relay_host + "'; hosting without relay.");
        return false;
    }
    auto* host = static_cast<ENetHost*>(host_);
    relay_ = {};
    relay_.role = RelayRole::Host;
    relay_.status = RelayStatus::Registering;
    relay_.host = address.host;
    relay_.control_port = control_port;
    relay_.token = token;
    relay_.started_ms = NowMs();
    ivcoop_enet_send_hook_fn = SendHook;
    SetRoute(host->socket, address.host, control_port);
    host->intercept = TransportIntercept;
    common::logging::LogInfo("Relay: registering session with " + FormatHost(address.host) + ":" +
                             std::to_string(control_port) + " ...");
    return true;
}

RelayInfo Transport::GetRelayInfo() const {
    std::lock_guard<std::mutex> lock(mutex_);
    RelayInfo info;
    if (relay_.role != RelayRole::Host) return info;
    info.status = relay_.status;
    info.public_port = relay_.public_port;
    std::memcpy(info.relay_ipv4.data(), &relay_.host, info.relay_ipv4.size()); // network order == dotted order
    return info;
}

void Transport::SendRelayLocked(uint8_t type, const std::vector<uint8_t>& body) {
    if (!host_) return;
    std::vector<uint8_t> frame = RelayFrame(type, body.size());
    frame.insert(frame.end(), body.begin(), body.end());
    SendRaw(static_cast<ENetHost*>(host_)->socket, relay_.host, relay_.control_port, frame);
}

void Transport::RelayTickLocked(uint64_t now_ms) {
    if (relay_.role == RelayRole::None || now_ms < relay_.next_register_ms) return;
    std::vector<uint8_t> body;
    AppendU32(body, relay_.token);

    if (relay_.role == RelayRole::Client) {
        // Keep asking the relay to admit us until it answers or ENet connects directly
        // (a direct host simply ignores these datagrams).
        if (relay_.joined || now_ms - relay_.started_ms > kRelayJoinWindowMs ||
            (connected_to_host_.load() && now_ms - relay_.started_ms > 2 * kRelayJoinRetryMs)) {
            relay_.role = RelayRole::None;
            return;
        }
        SendRelayLocked(kRelayJoin, body);
        relay_.next_register_ms = now_ms + kRelayJoinRetryMs;
        return;
    }

    if (relay_.status == RelayStatus::Registering && now_ms - relay_.started_ms >= kRelayUnreachableAfterMs) {
        relay_.status = RelayStatus::Unreachable;
        common::logging::LogError("Relay: no answer from " + FormatHost(relay_.host) + ":" +
                                  std::to_string(relay_.control_port) +
                                  " after " + std::to_string(kRelayUnreachableAfterMs / 1000) +
                                  "s. The relay may be down or its UDP port is not forwarded; "
                                  "the invite falls back to the direct address. Still retrying.");
    } else if (relay_.status == RelayStatus::Ready && now_ms - relay_.last_ack_ms >= kRelayLostAfterMs) {
        relay_.status = RelayStatus::Registering;
        relay_.started_ms = now_ms;
        common::logging::LogWarn("Relay: lost contact with the relay; re-registering.");
    }
    SendRelayLocked(kRelayRegister, body);
    relay_.next_register_ms = now_ms + (relay_.status == RelayStatus::Ready ? kRelayKeepaliveMs
                                        : relay_.status == RelayStatus::Unreachable ? kRelayUnreachableRetryMs
                                                                                    : kRelayRetryMs);
}

bool Transport::AttachTunnel(DatagramTunnel* tunnel) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!tunnel || !host_ || !is_host_.load()) return false;
    auto* host = static_cast<ENetHost*>(host_);
    auto route = std::make_shared<detail::TunnelRoute>();
    route->tunnel = tunnel;
    route->socket = host->socket;
    route->port = host->address.port;
    std::random_device rd;
    for (auto& b : route->secret) b = static_cast<uint8_t>(rd());
    RegisterTunnel(route);
    tunnel_ = route;
    ivcoop_enet_send_hook_fn = SendHook;
    host->intercept = TransportIntercept;
    common::logging::LogInfo("Steam: players can also join this session through Steam.");
    return true;
}

bool Transport::ConnectThroughTunnel(DatagramTunnel* tunnel, uint64_t host_key) {
    Stop();
    if (!tunnel || host_key == 0) return false;
    if (!AcquireEnet()) {
        common::logging::LogError("ENet initialization failed (Winsock unavailable).");
        return false;
    }
    // Bound to loopback only: everything this host sends goes through the tunnel.
    ENetAddress bind{};
    bind.host = LoopbackHost();
    bind.port = 0;
    ENetHost* client = enet_host_create(&bind, 1, kChannelCount, 0, 0);
    if (!client || client->address.port == 0) {
        common::logging::LogError("Could not create the local socket for a Steam join (" + LastSocketError() + ").");
        if (client) enet_host_destroy(client);
        ReleaseEnet();
        return false;
    }
    client->mtu = kTunnelMtu;
    auto route = std::make_shared<detail::TunnelRoute>();
    route->tunnel = tunnel;
    route->socket = client->socket;
    route->port = client->address.port;
    route->client = true;
    route->keys.push_back(host_key);
    std::random_device rd;
    for (auto& b : route->secret) b = static_cast<uint8_t>(rd());
    RegisterTunnel(route);
    ivcoop_enet_send_hook_fn = SendHook;
    client->intercept = TransportIntercept;

    const ENetAddress address = TunnelPeerAddress(0);
    ENetPeer* server_peer = enet_host_connect(client, &address, kChannelCount, 0);
    if (!server_peer) {
        common::logging::LogError("ENet could not start a connection through Steam.");
        UnregisterTunnel(client->socket);
        enet_host_destroy(client);
        ReleaseEnet();
        return false;
    }
    common::logging::LogInfo("Connecting to the host through Steam.");
    server_peer->data = DataFromPeerId(0);

    std::lock_guard<std::mutex> lock(mutex_);
    host_ = client;
    peers_.fill(nullptr);
    peer_connections_ = {};
    peers_[0] = server_peer;
    peer_rtt_ms_.fill(0);
    max_peers_ = 1;
    bound_port_.store(0);
    is_host_.store(false);
    connected_to_host_.store(false);
    running_.store(true);
    metrics_window_start_ms_ = NowMs();
    tx_bytes_window_ = 0;
    rx_bytes_window_ = 0;
    metrics_ = {};
    relay_ = {};
    tunnel_ = route;
    return true;
}

bool Transport::UsesTunnel() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return tunnel_ != nullptr;
}

void Transport::PumpTunnelLocked() {
    if (!tunnel_ || !host_) return;
    auto* host = static_cast<ENetHost*>(host_);
    uint64_t key = 0;
    std::vector<uint8_t> datagram;
    std::vector<uint8_t> frame;
    for (int i = 0; i < 256 && tunnel_->tunnel->ReceiveFrom(key, datagram); ++i) {
        if (datagram.empty() || datagram.size() > kTunnelMaxDatagram) continue;
        if (tunnel_->client ? key != tunnel_->KeyOf(0) : !tunnel_->tunnel->Admits(key)) continue;
        frame.assign(kTunnelMagic, kTunnelMagic + 4);
        frame.insert(frame.end(), tunnel_->secret.begin(), tunnel_->secret.end());
        for (int b = 0; b < 8; ++b) frame.push_back(static_cast<uint8_t>(key >> (8 * b)));
        frame.insert(frame.end(), datagram.begin(), datagram.end());
        SendRaw(host->socket, LoopbackHost(), tunnel_->port, frame);
    }
}

int Transport::HandleTunnelDatagramLocked(void* enet_host) {
    auto* host = static_cast<ENetHost*>(enet_host);
    const uint8_t* data = host->receivedData;
    const size_t size = host->receivedDataLength;
    if (!tunnel_ || host->receivedAddress.host != LoopbackHost() || host->receivedAddress.port != tunnel_->port ||
        size <= kTunnelHeaderSize || std::memcmp(data, kTunnelMagic, 4) != 0 ||
        std::memcmp(data + 4, tunnel_->secret.data(), kTunnelSecretSize) != 0) {
        return -1; // not one of ours
    }
    uint64_t key = 0;
    for (int b = 0; b < 8; ++b) key |= uint64_t(data[4 + kTunnelSecretSize + b]) << (8 * b);
    const uint16_t slot = tunnel_->SlotOf(key, !tunnel_->client);
    if (slot == detail::TunnelRoute::kNone) return 1;
    host->receivedAddress = TunnelPeerAddress(slot);
    host->receivedData = const_cast<uint8_t*>(data + kTunnelHeaderSize);
    host->receivedDataLength = size - kTunnelHeaderSize;
    return 0;
}

int Transport::HandleInterceptLocked(void* enet_host) {
    const int tunnel = HandleTunnelDatagramLocked(enet_host);
    if (tunnel >= 0) return tunnel;
    return HandleRelayDatagramLocked(enet_host);
}

int Transport::HandleRelayDatagramLocked(void* enet_host) {
    auto* host = static_cast<ENetHost*>(enet_host);
    const uint8_t* data = host->receivedData;
    const size_t size = host->receivedDataLength;
    if (relay_.role == RelayRole::None || host->receivedAddress.host != relay_.host ||
        host->receivedAddress.port != relay_.control_port || size < kRelayHeaderSize ||
        std::memcmp(data, kRelayMagic, 4) != 0 || data[4] != kRelayVersion) {
        return 0; // Not a relay frame: normal ENet traffic.
    }
    const uint8_t type = data[5];
    const uint8_t* body = data + kRelayHeaderSize;
    const size_t body_size = size - kRelayHeaderSize;

    if (type == kRelayData) {
        if (relay_.role != RelayRole::Host || body_size < 2) return 1;
        // Unwrap: ENet sees the datagram as coming from the client's virtual address.
        host->receivedAddress = VirtualPeerAddress(ReadU16(body));
        host->receivedData = const_cast<uint8_t*>(body + 2);
        host->receivedDataLength = body_size - 2;
        return 0;
    }
    if (body_size < 4 || ReadU32(body) != relay_.token) return 1;

    if (type == kRelayRegistered && body_size >= 12 && relay_.role == RelayRole::Host) {
        const uint16_t public_port = ReadU16(body + 4);
        const bool changed = relay_.status != RelayStatus::Ready || relay_.public_port != public_port;
        relay_.public_port = public_port;
        relay_.last_ack_ms = NowMs();
        relay_.status = RelayStatus::Ready;
        if (changed) {
            const uint8_t* seen = body + 6;
            common::logging::LogInfo(
                "Relay: ready. Players join through " + FormatHost(relay_.host) + ":" + std::to_string(public_port) +
                " (relay sees this host as " + std::to_string(seen[0]) + "." + std::to_string(seen[1]) + "." +
                std::to_string(seen[2]) + "." + std::to_string(seen[3]) + ":" + std::to_string(ReadU16(body + 10)) +
                "). No port forwarding needed on this PC.");
        }
    } else if (type == kRelayJoined && relay_.role == RelayRole::Client) {
        if (!relay_.joined) {
            common::logging::LogInfo("Relay: admitted to the session; connecting through the relay.");
        }
        relay_.joined = true;
    } else if (type == kRelayError && body_size >= 5) {
        const uint8_t code = body[4];
        const char* reason = code == 2 ? "too many sessions from this IP"
                             : code == 3 ? "the relay does not know this session (host stopped hosting or old invite)"
                             : code == 4 ? "the session is full on the relay"
                             : code == 6 ? "session token already in use on the relay"
                                         : "unknown error";
        if (relay_.role == RelayRole::Host) {
            relay_.status = RelayStatus::Unreachable;
            common::logging::LogError(std::string("Relay refused the session: ") + reason + ". Still retrying.");
        } else if (!relay_.error_logged) {
            relay_.error_logged = true;
            common::logging::LogError(std::string("Relay refused the join: ") + reason + ".");
        }
    }
    return 1;
}

void Transport::StartPollThread(uint32_t poll_timeout_ms) {
    if (thread_running_.exchange(true)) {
        return;
    }
    poll_thread_ = std::thread([this, poll_timeout_ms]() {
        while (thread_running_.load() && running_.load()) {
            Poll();
            if (poll_timeout_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(poll_timeout_ms));
        }
    });
}

void Transport::StopPollThread() {
    thread_running_.store(false);
    if (poll_thread_.joinable()) {
        poll_thread_.join();
    }
}

void Transport::Poll(uint32_t timeout_ms) {
    std::vector<std::variant<PeerEvent, RawPacket>> events;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!host_ || !running_.load()) {
            return;
        }
        ENetHost* host = static_cast<ENetHost*>(host_);
        FlushPendingSendsLocked();
        RelayTickLocked(NowMs());

        struct PollingScope {
            explicit PollingScope(Transport* t) { t_polling_transport = t; }
            ~PollingScope() { t_polling_transport = nullptr; }
        } polling_scope(this);
        PumpTunnelLocked();

        ENetEvent event{};
        uint32_t wait_ms = timeout_ms;
        while (enet_host_service(host, &event, wait_ms) > 0) {
            wait_ms = 0; // Drain remaining queued events immediately
            switch (event.type) {
                case ENET_EVENT_TYPE_CONNECT: {
                    if (is_host_.load()) {
                        const uint8_t slot = AllocatePeerSlotLocked(event.peer);
                        if (slot == 0) {
                            enet_peer_disconnect_now(event.peer, 0);
                            break;
                        }
                        event.peer->data = DataFromPeerId(slot);
                        peer_connections_[slot] = ++next_connection_id_;
                        events.emplace_back(PeerEvent{
                            PeerEventType::Connected,
                            slot,
                            FormatEnetAddress(event.peer->address),
                            event.peer->address.port,
                            peer_connections_[slot]
                        });
                    } else {
                        event.peer->data = DataFromPeerId(0);
                        peers_[0] = event.peer;
                        peer_connections_[0] = ++next_connection_id_;
                        connected_to_host_.store(true);
                        events.emplace_back(PeerEvent{
                            PeerEventType::Connected,
                            0,
                            FormatEnetAddress(event.peer->address),
                            event.peer->address.port,
                            peer_connections_[0]
                        });
                    }
                    break;
                }
                case ENET_EVENT_TYPE_RECEIVE: {
                    const uint8_t peer_id = event.peer->data ? PeerIdFromData(event.peer->data) : 0;
                    RawPacket pkt;
                    pkt.peer_id = peer_id;
                    pkt.connection_id = peer_connections_[peer_id];
                    pkt.channel = static_cast<common::protocol::NetChannel>(event.channelID);
                    pkt.bytes.assign(event.packet->data, event.packet->data + event.packet->dataLength);
                    rx_bytes_window_ += event.packet->dataLength;
                    enet_packet_destroy(event.packet);
                    events.emplace_back(std::move(pkt));
                    break;
                }
                case ENET_EVENT_TYPE_DISCONNECT: {
                    const uint8_t peer_id = event.peer->data ? PeerIdFromData(event.peer->data) : 0;
                    const auto connection_id = peer_connections_[peer_id];
                    event.peer->data = nullptr;
                    ReleasePeerSlotLocked(peer_id);
                    if (!is_host_.load()) {
                        connected_to_host_.store(false);
                    }
                    events.emplace_back(PeerEvent{
                        PeerEventType::Disconnected,
                        peer_id,
                        FormatEnetAddress(event.peer->address),
                        event.peer->address.port,
                        connection_id
                    });
                    break;
                }
                default:
                    break;
            }
        }

        FlushPendingSendsLocked();
        enet_host_flush(host);
        UpdateMetricsLocked(NowMs());
    }

    // Invoke handlers outside mutex_ so callbacks can safely call Send()/DisconnectPeer().
    PacketHandler pkt_cb;
    PeerEventHandler peer_cb;
    {
        std::lock_guard<std::mutex> lock(callback_mutex_);
        pkt_cb = handler_;
        peer_cb = peer_handler_;
    }

    for (const auto& event : events) {
        if (const auto* peer_event = std::get_if<PeerEvent>(&event)) {
            if (peer_cb) peer_cb(*peer_event);
        } else {
            if (pkt_cb) pkt_cb(std::get<RawPacket>(event));
        }
    }
}

bool Transport::Send(uint8_t peer_id, common::protocol::NetChannel channel, const std::vector<uint8_t>& bytes,
                     uint64_t connection_id) {
    if (!running_.load() || peer_id >= kPeerSlotCount || bytes.empty()) {
        return false;
    }
    PendingSend req;
    req.target_peer_id = peer_id;
    req.broadcast = false;
    req.channel = channel;
    req.bytes = bytes;
    req.connection_id = connection_id;
    std::lock_guard<std::mutex> lock(send_mutex_);
    pending_sends_.push(std::move(req));
    return true;
}

void Transport::Broadcast(common::protocol::NetChannel channel, const std::vector<uint8_t>& bytes, uint8_t exclude_peer_id) {
    if (!running_.load() || bytes.empty()) {
        return;
    }
    PendingSend req;
    req.broadcast = true;
    req.exclude_peer_id = exclude_peer_id;
    req.channel = channel;
    req.bytes = bytes;
    std::lock_guard<std::mutex> lock(send_mutex_);
    pending_sends_.push(std::move(req));
}

void Transport::DisconnectPeer(uint8_t peer_id, bool immediate, uint64_t connection_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!host_ || peer_id >= kPeerSlotCount || !peers_[peer_id]) {
        return;
    }
    if (connection_id != 0 && peer_connections_[peer_id] != connection_id) return;
    ENetPeer* peer = static_cast<ENetPeer*>(peers_[peer_id]);
    if (immediate) {
        enet_peer_disconnect_now(peer, 0);
        ReleasePeerSlotLocked(peer_id);
        if (!is_host_.load()) {
            connected_to_host_.store(false);
        }
    } else {
        // Put pending reliable responses into ENet before scheduling the disconnect.
        FlushPendingSendsLocked();
        enet_peer_disconnect_later(peer, 0);
    }
}

void Transport::SetPacketHandler(PacketHandler handler) {
    std::lock_guard<std::mutex> lock(callback_mutex_);
    handler_ = std::move(handler);
}

void Transport::SetPeerEventHandler(PeerEventHandler handler) {
    std::lock_guard<std::mutex> lock(callback_mutex_);
    peer_handler_ = std::move(handler);
}

uint32_t Transport::GetPeerRttMs(uint8_t peer_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (peer_id >= kPeerSlotCount) return 0;
    return peer_rtt_ms_[peer_id];
}

NetworkMetrics Transport::GetMetrics() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return metrics_;
}

void Transport::FlushPendingSendsLocked() {
    std::queue<PendingSend> local;
    {
        std::lock_guard<std::mutex> slock(send_mutex_);
        std::swap(local, pending_sends_);
    }

    while (!local.empty()) {
        const auto& req = local.front();
        const enet_uint32 flags = FlagsForChannel(req.channel);
        const uint8_t chan_id = static_cast<uint8_t>(req.channel);

        if (req.broadcast) {
            for (size_t i = 0; i < kPeerSlotCount; ++i) {
                if (i == req.exclude_peer_id || !peers_[i]) continue;
                ENetPacket* packet = enet_packet_create(req.bytes.data(), req.bytes.size(), flags);
                if (packet && enet_peer_send(static_cast<ENetPeer*>(peers_[i]), chan_id, packet) == 0) {
                    tx_bytes_window_ += req.bytes.size();
                } else if (packet) {
                    enet_packet_destroy(packet);
                }
            }
        } else if (req.target_peer_id < kPeerSlotCount && peers_[req.target_peer_id] &&
                   (req.connection_id == 0 || peer_connections_[req.target_peer_id] == req.connection_id)) {
            ENetPacket* packet = enet_packet_create(req.bytes.data(), req.bytes.size(), flags);
            if (packet && enet_peer_send(static_cast<ENetPeer*>(peers_[req.target_peer_id]), chan_id, packet) == 0) {
                tx_bytes_window_ += req.bytes.size();
            } else if (packet) {
                enet_packet_destroy(packet);
            }
        }
        local.pop();
    }
}

void Transport::UpdateMetricsLocked(uint64_t now_ms) {
    uint8_t count = 0;
    uint32_t max_rtt = 0;
    float max_loss = 0.0f;

    for (size_t i = 0; i < kPeerSlotCount; ++i) {
        if (!peers_[i]) {
            peer_rtt_ms_[i] = 0;
            continue;
        }
        auto* peer = static_cast<ENetPeer*>(peers_[i]);
        if (peer->state == ENET_PEER_STATE_CONNECTED) {
            ++count;
            peer_rtt_ms_[i] = peer->roundTripTime;
            max_rtt = std::max(max_rtt, peer->roundTripTime);
            const float loss_pct = (static_cast<float>(peer->packetLoss) / static_cast<float>(ENET_PEER_PACKET_LOSS_SCALE)) * 100.0f;
            max_loss = std::max(max_loss, loss_pct);
        }
    }

    metrics_.connected_peers = count;
    metrics_.rtt_ms = max_rtt;
    metrics_.packet_loss_pct = max_loss;

    if (now_ms > metrics_window_start_ms_ && (now_ms - metrics_window_start_ms_) >= 500) {
        const float secs = static_cast<float>(now_ms - metrics_window_start_ms_) / 1000.0f;
        metrics_.tx_kbps = (static_cast<float>(tx_bytes_window_) * 8.0f / 1000.0f) / secs;
        metrics_.rx_kbps = (static_cast<float>(rx_bytes_window_) * 8.0f / 1000.0f) / secs;
        tx_bytes_window_ = 0;
        rx_bytes_window_ = 0;
        metrics_window_start_ms_ = now_ms;
    }
}

uint8_t Transport::AllocatePeerSlotLocked(void* enet_peer) {
    for (uint8_t slot = 1; slot <= max_peers_ && slot < kPeerSlotCount; ++slot) {
        if (!peers_[slot]) {
            peers_[slot] = enet_peer;
            return slot;
        }
    }
    return 0;
}

void Transport::ReleasePeerSlotLocked(uint8_t peer_id) {
    if (peer_id < kPeerSlotCount) {
        peers_[peer_id] = nullptr;
        peer_connections_[peer_id] = 0;
        peer_rtt_ms_[peer_id] = 0;
    }
}

} // namespace ivcoop::net
