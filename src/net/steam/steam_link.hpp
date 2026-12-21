#pragma once
// Steam as a way into a co-op game, beside the invite code, the relay and LAN: the host's game makes a private
// Steam lobby holding the session's token, the host invites friends with Steam's own invite dialog, and an
// accepted invite gives the friend's game the host to join. ENet's datagrams then go through Steam P2P (Valve's
// relays when the players cannot reach each other), so nobody needs an address or an open port.
#include "net/datagram_tunnel.hpp"

#include <cstdint>
#include <optional>

namespace ivcoop::net::steam {

struct SteamJoin {
    uint64_t host = 0;  // the lobby owner: the host's Steam id
    uint32_t token = 0; // the session token
    int protocol = 0;
    int episode = -1;
};

enum class LobbyState : uint8_t { None, Creating, Ready, Failed };

class SteamLink : public DatagramTunnel {
public:
    virtual bool Available() const = 0;
    virtual void Tick(uint64_t now_ms) = 0; // the game's thread
    virtual void HostLobby(uint32_t token, int protocol, int episode) = 0;
    virtual void LeaveHostedLobby() = 0;
    // The lobby of an accepted invite is kept after leaving its session (to rejoin it); left when hosting,
    // when another invite is accepted, and when the game ends.
    virtual void LeaveJoinedLobby() = 0;
    virtual LobbyState HostedLobby() const = 0;
    // Steam's invite dialog over the game for the hosted lobby: false without a ready lobby or Steam's overlay.
    virtual bool OpenInviteDialog() = 0;
    // A friend's invite this player accepted, read from its lobby: taken once.
    virtual std::optional<SteamJoin> TakeJoin() = 0;
};

} // namespace ivcoop::net::steam
