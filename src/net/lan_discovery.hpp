#pragma once

#include "common/types.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ivcoop::net {

struct LanServerBeacon {
    std::string host_ip;
    uint16_t game_port = common::kDefaultPort;
    uint16_t protocol_version = common::kProtocolVersion;
    common::Episode episode = common::Episode::Unknown;
    uint8_t player_count = 1;
    uint8_t max_players = common::kMaxPlayers;
    uint32_t session_token = 0;
    std::string host_name;

    bool SameEndpoint(const LanServerBeacon& other) const noexcept {
        return host_ip == other.host_ip && game_port == other.game_port;
    }
};

class LanSessionList {
public:
    void Update(std::vector<LanServerBeacon> beacons, common::Episode episode, uint64_t now_ms);
    const LanServerBeacon* Selected() const noexcept;
    std::size_t Size() const noexcept { return sessions_.size(); }
    void SelectNext() noexcept;
    void Clear() noexcept;

private:
    struct RecentSession {
        LanServerBeacon beacon;
        uint64_t seen_at_ms;
    };

    std::vector<RecentSession> sessions_;
    std::size_t selected_index_ = 0;
};

// Lightweight non-blocking UDP LAN broadcast announcer/listener (port 7789 by default).
class LanDiscovery {
public:
    LanDiscovery();
    ~LanDiscovery();

    LanDiscovery(const LanDiscovery&) = delete;
    LanDiscovery& operator=(const LanDiscovery&) = delete;

    bool OpenListener(uint16_t discovery_port = common::kDefaultLanDiscoveryPort);
    bool BroadcastBeacon(const LanServerBeacon& beacon, uint16_t discovery_port = common::kDefaultLanDiscoveryPort);
    std::vector<LanServerBeacon> PollBeacons();
    void Close();

private:
    intptr_t socket_ = -1;
    bool wsa_acquired_ = false;
};

} // namespace ivcoop::net
