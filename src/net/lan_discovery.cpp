#include "net/lan_discovery.hpp"

#include "common/protocol/serializer.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#endif

#include <algorithm>
#include <cstring>
#include <utility>

namespace ivcoop::net {
namespace {

constexpr uint8_t kBeaconMagic[4] = {'I', 'V', 'C', 'B'};

#ifdef _WIN32
std::vector<uint8_t> EncodeBeacon(const LanServerBeacon& b) {
    common::protocol::ByteWriter w;
    for (uint8_t m : kBeaconMagic) w.WriteU8(m);
    w.WriteU16(b.game_port);
    w.WriteU16(b.protocol_version);
    w.WriteU8(static_cast<uint8_t>(b.episode));
    w.WriteU8(b.player_count);
    w.WriteU8(b.max_players);
    w.WriteU32(b.session_token);
    w.WriteString(b.host_name);
    return w.Take();
}

bool DecodeBeacon(const uint8_t* data, size_t size, const std::string& sender_ip, LanServerBeacon& out) {
    if (size < 4 || std::memcmp(data, kBeaconMagic, 4) != 0) return false;
    common::protocol::ByteReader r(data + 4, size - 4);
    uint8_t raw_ep = 255;
    if (!r.ReadU16(out.game_port) ||
        !r.ReadU16(out.protocol_version) ||
        !r.ReadU8(raw_ep) ||
        !r.ReadU8(out.player_count) ||
        !r.ReadU8(out.max_players) ||
        !r.ReadU32(out.session_token) ||
        !r.ReadString(out.host_name, 64) || r.Remaining() != 0) {
        return false;
    }
    if (out.game_port == 0 || out.session_token == 0 || out.player_count == 0 ||
        out.max_players < 2 || out.max_players > common::kMaxPlayers || out.player_count > out.max_players ||
        raw_ep > static_cast<uint8_t>(common::Episode::TBoGT)) return false;
    out.episode = static_cast<common::Episode>(raw_ep);
    out.host_ip = sender_ip;
    return true;
}
#endif

} // namespace

void LanSessionList::Update(std::vector<LanServerBeacon> beacons, common::Episode episode, uint64_t now_ms) {
    constexpr uint64_t beacon_lifetime_ms = 5000;
    constexpr std::size_t max_sessions = 16;
    const auto* selected = Selected();
    const std::string selected_ip = selected ? selected->host_ip : std::string{};
    const uint16_t selected_port = selected ? selected->game_port : 0;
    std::erase_if(sessions_, [&](const RecentSession& session) {
        return session.beacon.episode != episode || now_ms - session.seen_at_ms >= beacon_lifetime_ms;
    });

    for (auto& beacon : beacons) {
        const auto existing = std::ranges::find_if(sessions_, [&](const RecentSession& session) {
            return session.beacon.SameEndpoint(beacon);
        });
        const bool available = beacon.protocol_version == common::kProtocolVersion && beacon.episode == episode &&
                               beacon.player_count < beacon.max_players;
        if (existing != sessions_.end()) {
            if (available) *existing = {std::move(beacon), now_ms};
            else sessions_.erase(existing);
        } else if (available && sessions_.size() < max_sessions) {
            sessions_.push_back({std::move(beacon), now_ms});
        }
    }

    const auto current = std::ranges::find_if(sessions_, [&](const RecentSession& session) {
        return session.beacon.host_ip == selected_ip && session.beacon.game_port == selected_port;
    });
    selected_index_ = current == sessions_.end() ? 0 : static_cast<std::size_t>(current - sessions_.begin());
}

const LanServerBeacon* LanSessionList::Selected() const noexcept {
    return sessions_.empty() ? nullptr : &sessions_[selected_index_].beacon;
}

void LanSessionList::SelectNext() noexcept {
    if (!sessions_.empty()) selected_index_ = (selected_index_ + 1) % sessions_.size();
}

void LanSessionList::Clear() noexcept {
    sessions_.clear();
    selected_index_ = 0;
}

LanDiscovery::LanDiscovery() = default;

LanDiscovery::~LanDiscovery() {
    Close();
}

bool LanDiscovery::OpenListener(uint16_t discovery_port) {
#ifdef _WIN32
    Close();
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        return false;
    }
    wsa_acquired_ = true;

    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        Close();
        return false;
    }

    int reuse = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    int bcast = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));
    u_long non_blocking = 1;
    ioctlsocket(s, FIONBIO, &non_blocking);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(discovery_port);

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        closesocket(s);
        Close();
        return false;
    }

    socket_ = static_cast<intptr_t>(s);
    return true;
#else
    (void)discovery_port;
    return false;
#endif
}

bool LanDiscovery::BroadcastBeacon(const LanServerBeacon& beacon, uint16_t discovery_port) {
#ifdef _WIN32
    SOCKET s = static_cast<SOCKET>(socket_);
    bool temp_socket = false;
    WSADATA wsa{};
    if (s == INVALID_SOCKET) {
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
        s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET) {
            WSACleanup();
            return false;
        }
        int bcast = 1;
        setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));
        temp_socket = true;
    }

    const std::vector<uint8_t> bytes = EncodeBeacon(beacon);
    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_addr.s_addr = INADDR_BROADCAST;
    dest.sin_port = htons(discovery_port);

    const int sent = sendto(
        s,
        reinterpret_cast<const char*>(bytes.data()),
        static_cast<int>(bytes.size()),
        0,
        reinterpret_cast<sockaddr*>(&dest),
        sizeof(dest)
    );

    if (temp_socket) {
        closesocket(s);
        WSACleanup();
    }
    return sent == static_cast<int>(bytes.size());
#else
    (void)beacon;
    (void)discovery_port;
    return false;
#endif
}

std::vector<LanServerBeacon> LanDiscovery::PollBeacons() {
    std::vector<LanServerBeacon> out;
#ifdef _WIN32
    if (socket_ == static_cast<intptr_t>(INVALID_SOCKET)) return out;
    SOCKET s = static_cast<SOCKET>(socket_);

    uint8_t buf[512]{};
    sockaddr_in sender{};
    int sender_len = sizeof(sender);
    for (int i = 0; i < 16; ++i) {
        const int n = recvfrom(
            s,
            reinterpret_cast<char*>(buf),
            sizeof(buf),
            0,
            reinterpret_cast<sockaddr*>(&sender),
            &sender_len
        );
        if (n <= 0) break;

        char ip_buf[64]{};
        inet_ntop(AF_INET, &sender.sin_addr, ip_buf, sizeof(ip_buf));
        LanServerBeacon beacon;
        if (DecodeBeacon(buf, static_cast<size_t>(n), ip_buf, beacon)) {
            out.push_back(std::move(beacon));
        }
    }
#endif
    return out;
}

void LanDiscovery::Close() {
#ifdef _WIN32
    if (socket_ != static_cast<intptr_t>(INVALID_SOCKET)) {
        closesocket(static_cast<SOCKET>(socket_));
        socket_ = -1;
    }
    if (wsa_acquired_) {
        WSACleanup();
        wsa_acquired_ = false;
    }
#endif
}

} // namespace ivcoop::net
