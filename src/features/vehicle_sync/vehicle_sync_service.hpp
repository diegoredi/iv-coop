#pragma once

#include "common/protocol/messages.hpp"
#include "common/types.hpp"
#include "net/snapshot_buffer.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ivcoop::features::vehicle_sync {

struct VehicleState {
    common::EntityNetId vehicle_net_id = 0;
    std::string model_name;
    bool has_driver = false;
    bool has_pose = false;
    bool airborne = false;
    common::PlayerId driver_id = 0;
    std::array<std::optional<common::PlayerId>, common::kMaxVehicleSeats> seats{};

    common::Vec3 position{};
    common::Quat rotation{};
    common::Vec3 velocity{};
    common::Vec3 angular_velocity{};
    float engine_health = 1000.0f;
    float body_health = 1000.0f;
    float steering_angle = 0.0f;
    float throttle = 0.0f;
    float brake = 0.0f;
    bool siren_on = false;
    uint8_t lights = 0;
    bool horn_on = false;
    uint8_t radio_station = 0;
    uint8_t doors_open = 0;
    uint8_t doors_damaged = 0;
    uint8_t windows_broken = 0;

    uint64_t last_rx_ms = 0;
    net::RemoteClock clock;
    net::VehicleSnapshotBuffer buffer{32, 150};
};

class VehicleSyncService {
public:
    void Tick(float dt_sec);
    void UpdateInterpolation(uint64_t now_ms, uint64_t interp_delay_ms = common::kDefaultInterpolationDelayMs);

    void SetDriverAuthority(common::EntityNetId veh_id, common::PlayerId driver_id);
    bool ApplyOccupancyEvent(const common::protocol::VehicleOccupancyEventMsg& msg, std::string& out_reason);
    bool ApplyRemoteSnapshot(
        const common::protocol::VehicleSnapshotMsg& msg,
        common::PlayerId local_player_id,
        uint64_t receive_time_ms
    );
    void RememberLocalDriverPose(const common::protocol::VehicleSnapshotMsg& msg);
    std::optional<common::protocol::VehicleParkedPoseMsg> GetParkedPose(common::EntityNetId id) const;
    bool ApplyParkedPose(const common::protocol::VehicleParkedPoseMsg& msg);
    void RemovePlayerFromAllVehicles(common::PlayerId player_id);
    void ClearAll();
    void RemoveVehicle(common::EntityNetId id) { vehicles_.erase(id); }

    std::optional<VehicleState> GetVehicle(common::EntityNetId veh_id) const;
    const VehicleState* FindVehicle(common::EntityNetId veh_id) const noexcept;
    std::optional<std::pair<common::EntityNetId, int8_t>> FindPlayerSeat(common::PlayerId player_id) const;
    std::vector<common::EntityNetId> VehicleIds() const;

private:
    std::unordered_map<common::EntityNetId, VehicleState> vehicles_;
};

} // namespace ivcoop::features::vehicle_sync
